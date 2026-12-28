// safety_cfg_write -- the ESP-side WRITER half of the Pico safety-parameter
// mirror, the sibling of safety_cfg_store.c's reader half.
//
// Everything in this file is one primitive expressed at several widths:
// stage (SET_PARAM), commit (COMMIT_CONFIG, or SAFETY_CMD_APPLY_CONFIG_
// VOLATILE for the RAM-only install), then CONFIRM BY FORCED LIVE READ-BACK
// (GET_CONFIG_PAGE) -- "never trust a bare ACK". It also owns the numeric
// classification of a Pico refusal (safety_ceiling_refusal_class_t), which
// control flow must use instead of substring-matching prose reasons.
//
// WHY THIS LIVES IN safety/ AND NOT http/ (2026-09-16): it used to live in
// drivers/http/safety_cfg_http.c, so drivers/safety/safety_ceiling_sync.c --
// a safety module -- had to include an http/ header to reach it, a layering
// inversion. That inversion was not cosmetic: an attempt to close it by
// deleting the #include left the call with NO PROTOTYPE IN SCOPE, C assumed
// "extern int f()", the float target went through default argument promotion,
// and the Pico ceiling was written as 0. The compiler only WARNED; a host
// test caught it. This module is the real fix -- the set-and-confirm
// primitive over the safety link is safety-layer work, and http/ is now one
// of its CALLERS, not its owner. -Werror=implicit-function-declaration is
// now set on this component so that same mistake can never compile again.
//
// This file must not gain any HTTP, httpd_req_t or form-parsing dependency.
// Body parsing stays in http/safety_cfg_http.c; it hands the pairs here.

#include "esp_attr.h" /* EXT_RAM_BSS_ATTR (RAM-04, 2026-10-16: task-only data, no ISR/DMA/cache-off access) */
#include "safety_cfg_write.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "estop_verification.h"
#include "kilnlink/kilnlink_commit_config_rejected.h"
#include "kilnlink/kilnlink_set_param.h" /* KILNLINK_SET_PARAM_DISCARD_STAGED_ID, M3 */
#include "safety_ceiling_policy.h" /* safety_ceiling_refusal_class_t */
#include "safety_ceiling_sync.h"   /* SAFETY_PARAM_ID_ABS_MAX_TEMP_C -- the
                                    * ceiling field apply_package_and_confirm()
                                    * deliberately excludes. No cycle: that
                                    * header includes only safety_ceiling_
                                    * policy.h/safety_link.h, never this one. */
#include "safety_cfg_persist_verdict.h"
#include "kiln_cfg_store.h" /* kiln_cfg_store_refresh_active_pico_half() -- KCFG-STALE */
#include "safety_cfg_store.h"
#include "safety_link.h"

/* Parses one pair's text value against `type` into `out`. Returns false
 * (out untouched) on a malformed number or a bool/enum value that fails
 * strtoul/strtof's own parse -- range-checking beyond "fits the wire type"
 * is deliberately NOT done here (e.g. tc_source's enum range): that
 * cross-field/enum-range validation is COMMIT_CONFIG's job on the Pico,
 * per COMMISSIONING.md sec 2's "validation happens at COMMIT_CONFIG, not at
 * SET_PARAM, because the rules that matter are cross-field" -- duplicating
 * a second, possibly-diverging range check here would be exactly the kind
 * of two-definitions-of-valid this codebase's other stores avoid. */
bool safety_cfg_write_parse_value_for_type(const char *text, uint8_t type, kilnlink_param_value_t *out)
{
    char *end = NULL;
    switch (type) {
    case KILNLINK_PARAM_TYPE_BOOL: {
        long v = strtol(text, &end, 10);
        if (end == text || *end != '\0' || (v != 0 && v != 1)) {
            return false;
        }
        out->bool_val = (uint8_t)v;
        return true;
    }
    case KILNLINK_PARAM_TYPE_U8: {
        long v = strtol(text, &end, 10);
        if (end == text || *end != '\0' || v < 0 || v > 0xFF) {
            return false;
        }
        out->u8_val = (uint8_t)v;
        return true;
    }
    case KILNLINK_PARAM_TYPE_U16: {
        long v = strtol(text, &end, 10);
        if (end == text || *end != '\0' || v < 0 || v > 0xFFFF) {
            return false;
        }
        out->u16_val = (uint16_t)v;
        return true;
    }
    case KILNLINK_PARAM_TYPE_F32: {
        float v = strtof(text, &end);
        if (end == text || *end != '\0' || !isfinite(v)) {
            return false;
        }
        out->f32_val = v;
        return true;
    }
    default:
        return false;
    }
}

/* Forward declaration -- confirm_commit_landed() below needs this before its
 * own definition later in the file (kept where it always lived, right next
 * to safety_cfg_write_apply_pairs() which is its other caller). */
static const char *commit_reject_reason_words(uint8_t reason);

/* Forward declaration -- confirm_commit_landed() below needs this before its
 * own definition later in the file (kept next to commit_reject_reason_words(),
 * which every call site of this function already pairs with). */
static safety_ceiling_refusal_class_t reject_reason_to_refusal_class(uint8_t reason);

/* True if two kilnlink_param_value_t of the same wire `type` hold the same
 * value. F32 is compared bit-for-bit (memcmp), not with an epsilon -- both
 * ends of this link encode/decode the identical 4-byte IEEE-754 layout
 * (kilnlink_param_value.h), so a value that survived SET_PARAM -> COMMIT_CONFIG
 * -> flash -> GET_CONFIG_PAGE unchanged reads back BIT-IDENTICAL or it did not
 * survive at all; there is no legitimate case of "close enough" here. */
static bool param_value_equal(uint8_t type, const kilnlink_param_value_t *a, const kilnlink_param_value_t *b)
{
    switch (type) {
    case KILNLINK_PARAM_TYPE_BOOL: return a->bool_val == b->bool_val;
    case KILNLINK_PARAM_TYPE_U8:   return a->u8_val == b->u8_val;
    case KILNLINK_PARAM_TYPE_U16:  return a->u16_val == b->u16_val;
    case KILNLINK_PARAM_TYPE_F32:  return memcmp(&a->f32_val, &b->f32_val, sizeof(a->f32_val)) == 0;
    default:                       return false;
    }
}

/* Positive confirmation that a commit this function just reported ACKed (and
 * not rejected within safety_link_send_commit_config()'s own reply window)
 * actually landed on the Pico's flash, per COMMISSIONING.md/the 2026-08-26
 * commissioning-write audit: "ok cannot fail" because SET_PARAM/COMMIT_CONFIG
 * are both fire-and-forget broadcasts (uart_protocol_send_broadcast() reports
 * only "the local UART accepted the bytes"), and a REJECTED reply that misses
 * the ~144 ms reply window used to be silently discarded, defining "no
 * rejection seen" as acceptance.
 *
 * This function is what turns that around: it forces a LIVE re-fetch of the
 * Pico's just-committed record (safety_cfg_store_refetch(), a real blocking
 * round trip -- never the ESP's own stale NVS cache) and checks that every
 * field THIS caller just submitted now reads back exactly the value that was
 * sent. That is strictly stronger than comparing config_crc before/after:
 * a commit that legitimately writes bytes identical to what was already
 * committed bumps nothing a CRC could detect, but the read-back still
 * matches what was sent, so it is correctly reported as success. Only a
 * field that reads back UNSET, or SET to something other than what was sent,
 * is reported as a failure -- i.e. the only two ways a "successful" commit
 * could still be a lie.
 *
 * Returns true (reason_out untouched) iff every submitted pair's value is
 * confirmed. On failure, reason_out names the first mismatching field and, if
 * a COMMIT_CONFIG_REJECTED frame turns up late in the stash while this
 * function was busy doing the live re-fetch (safety_link_take_stashed_
 * commit_rejected()), attaches the Pico's OWN reason instead of a generic
 * "does not match" message -- the read-back is what DECIDES pass/fail, the
 * stash only explains WHY when it can.
 *
 * `out_class` (may be NULL) receives the machine-readable refusal
 * classification whenever this returns false -- 2026-09-10 opus review
 * finding. Defaults to SAFETY_CEILING_REFUSAL_OTHER (never a guessed
 * ARMED) unless a stashed COMMIT_CONFIG_REJECTED frame is actually found,
 * in which case it is set from that frame's own numeric reason via
 * reject_reason_to_refusal_class() -- exactly mirroring what reason_out's
 * prose says in that branch, just as a number instead of a substring to
 * grep for.
 *
 * `nonblocking_refetch` -- 2026-09-10 opus review, second finding: this
 * function used to call the blocking safety_cfg_store_refetch() (portMAX_
 * DELAY) unconditionally, which was correct for its original httpd-worker
 * callers but became a rule violation once the ceiling-reconcile path
 * (safety_ceiling_sync.c) started calling into safety_cfg_write_apply_pairs()/this function
 * from safety_poll_task itself, via safety_cfg_write_set_and_confirm_f32().
 * safety_cfg_store.h's own safety_cfg_store_refetch_nonblocking() doc
 * comment states the rule this serves: safety_poll_task must never block
 * on s_store_lock behind an httpd commissioning POST. Pass true only from
 * a safety_poll_task caller; every httpd-worker caller keeps passing
 * false, unchanged. A non-blocking refetch that loses the lock race
 * reports failure here (SAFETY_CEILING_REFUSAL_OTHER, via the "could not
 * read the config back" branch below) exactly like a comms failure would
 * -- the caller's own backoff/retry-next-tick contract already covers
 * this, same as safety_cfg_store_maybe_refetch()'s existing non-blocking
 * use. */
/* F3: how long a blocking caller waits for a post-commit DIAG to clear VOLATILE_DIRTY. */
/* LOW-4 (safety-link fix batch 2): DIAG is sent every 2 s, so 3 s let ONE dropped
 * frame turn a persisted commit into a false UNCONFIRMED. 5 s covers two periods
 * plus margin and is still bounded (httpd/worker callers only). */
#define SAFETY_CFG_PERSIST_WAIT_MS 5000
#define SAFETY_CFG_PERSIST_POLL_MS 100

static bool confirm_commit_landed(SafetyLinkClass *link, const safety_cfg_post_pair_t *pairs, int n_pairs,
                                   char *reason_out, size_t reason_cap, safety_ceiling_refusal_class_t *out_class,
                                   bool nonblocking_refetch, bool require_persisted,
                                   uint32_t diag_applied_before_commit)
{
    if (out_class) {
        *out_class = SAFETY_CEILING_REFUSAL_OTHER;
    }
    uint16_t best_known_crc = 0;
    bool peer_known = false;
    (void)safety_link_get_peer_build_status(link, &peer_known, NULL, NULL, NULL, NULL, NULL, NULL,
                                             &best_known_crc);

    bool refetch_ok = nonblocking_refetch
                           ? safety_cfg_store_refetch_nonblocking(link, peer_known ? best_known_crc : 0)
                           : safety_cfg_store_refetch(link, peer_known ? best_known_crc : 0);
    if (!refetch_ok) {
        /* 2026-09-10 opus review, lower-priority finding: safety_link_take_
         * stashed_commit_rejected() is CONSUMING -- whichever caller reads
         * the stash first, on either path through apply_pairs_ex(), removes
         * it for everyone else. Now that the ceiling-reconcile path runs on
         * a fixed 30s ARMED backoff (restored from the earlier ~6-9s
         * jittered cadence), it competes for this one-shot frame with an
         * interactive commissioning POST far less often than it did before
         * this fix -- but the race is not eliminated, just made rarer. An
         * operator's own POST can still occasionally lose its own rejection
         * reason to a background reconcile attempt that happened to refetch
         * first. Separately: this branch classifies from whatever is in the
         * stash when THIS refetch failed -- a stale ARMED rejection left
         * over from an earlier, unrelated POST can misclassify what is
         * actually a fresh comms failure here. Harmless in effect (the
         * worst case is an ARMED-length backoff applied to a comms hiccup,
         * never the reverse), but the classification is not the certainty
         * the code around it implies. */
        uint16_t rp = 0;
        uint8_t rr = 0;
        if (safety_link_take_stashed_commit_rejected(link, &rp, &rr)) {
            if (out_class) {
                *out_class = reject_reason_to_refusal_class(rr);
            }
            uint8_t rt = 0;
            const char *rn = NULL;
            if (rp != KILNLINK_COMMIT_CONFIG_REJECTED_NO_PARAM_ID && safety_cfg_store_lookup(rp, &rt, &rn)) {
                snprintf(reason_out, reason_cap,
                         "commit rejected: %s (id %u) -- %s -- values were staged but NOT written", rn,
                         (unsigned)rp, commit_reject_reason_words(rr));
            } else {
                snprintf(reason_out, reason_cap, "commit rejected: %s -- values were staged but NOT written",
                         commit_reject_reason_words(rr));
            }
        } else {
            snprintf(reason_out, reason_cap,
                     "the safety processor accepted the commit but this board could not read the "
                     "config back to confirm it -- treating the write as UNCONFIRMED, not successful");
        }
        return false;
    }

    for (int i = 0; i < n_pairs; i++) {
        uint8_t type = 0;
        const char *name = NULL;
        if (!safety_cfg_store_lookup(pairs[i].param_id, &type, &name)) {
            /* 2026-08-27 audit fix (LOW): this used to be `continue`, silently
             * SKIPPING verification of a pair whose lookup failed -- believed
             * unreachable (safety_cfg_write_apply_pairs() already refused any unknown id
             * before staging began), but a skipped verification that then
             * lets the OVERALL commit report success is exactly the failure
             * shape this whole audit exists to close. If this branch is ever
             * actually reached, the honest answer is "could not confirm",
             * never "confirmed". */
            snprintf(reason_out, reason_cap,
                     "internal error: could not verify id %u (%s) after commit -- treating the write "
                     "as UNCONFIRMED, not successful",
                     (unsigned)pairs[i].param_id, name ? name : "unknown");
            return false;
        }
        kilnlink_param_value_t sent;
        if (!safety_cfg_write_parse_value_for_type(pairs[i].value_text, type, &sent)) {
            /* Same reasoning as the lookup failure just above -- believed
             * unreachable (safety_cfg_write_apply_pairs() already parsed this value
             * successfully before staging), same fail-closed answer. */
            snprintf(reason_out, reason_cap,
                     "internal error: could not re-verify the value submitted for %s (id %u) after "
                     "commit -- treating the write as UNCONFIRMED, not successful",
                     name, (unsigned)pairs[i].param_id);
            return false;
        }

        bool found = false;
        safety_cfg_param_t confirmed = {0};
        size_t count = safety_cfg_store_param_count();
        for (size_t j = 0; j < count; j++) {
            safety_cfg_param_t row;
            if (safety_cfg_store_get_by_index(j, &row) && row.param_id == pairs[i].param_id) {
                confirmed = row;
                found = true;
                break;
            }
        }

        if (!found || !confirmed.set || !param_value_equal(type, &confirmed.value, &sent)) {
            uint16_t rp = 0;
            uint8_t rr = 0;
            if (safety_link_take_stashed_commit_rejected(link, &rp, &rr) &&
                (rp == pairs[i].param_id || rp == KILNLINK_COMMIT_CONFIG_REJECTED_NO_PARAM_ID)) {
                if (out_class) {
                    *out_class = reject_reason_to_refusal_class(rr);
                }
                snprintf(reason_out, reason_cap,
                         "commit rejected: %s (id %u) -- %s -- values were staged but NOT written", name,
                         (unsigned)pairs[i].param_id, commit_reject_reason_words(rr));
            } else if (pairs[i].param_id == 0x031Fu) {
                int ch[3] = { -1, -1, -1 };
                for (size_t k = 0; k < count; k++) {
                    safety_cfg_param_t r2;
                    if (safety_cfg_store_get_by_index(k, &r2) && r2.param_id >= 0x0320u && r2.param_id <= 0x0322u &&
                        r2.set) {
                        ch[r2.param_id - 0x0320u] = (int)r2.value.u8_val;
                    }
                }
                snprintf(reason_out, reason_cap,
                         "the safety processor ACKed the commit, but ct_topology (id 799) does not read back "
                         "as submitted -- ct_topology follows the committed zone_ct_channel map (ids 800-802), "
                         "currently {%d,%d,%d} (identity {0,1,2} = per-zone, anything else = summed); "
                         "write the map together with the topology -- treating the write as FAILED",
                         ch[0], ch[1], ch[2]);
            } else {
                snprintf(reason_out, reason_cap,
                         "the safety processor ACKed the commit, but %s (id %u) does not read back "
                         "as the submitted value -- the commit was acknowledged, so part of the values may be active on the "
                         "safety processor: read the current values back before trusting this page (possible cause: staged edits "
                         "are discarded after 5 s without a context frame or an ESP reboot before the commit)",
                         name, (unsigned)pairs[i].param_id);
            }
            return false;
        }
    }
    if (require_persisted) {
        /* F3 (safety link review 2026-10-09): the read-back above serves the
         * Pico's RAM record, which matches a prior volatile install even when
         * the Pico refused the persistent write. Also require DIAG
         * CONFIG_VOLATILE_DIRTY clear. The DIAG may predate the commit, so a
         * blocking caller waits briefly for the next one; the poll-task
         * (nonblocking) caller must not sleep -- it is what delivers DIAG --
         * and reports unconfirmed, retried on its own backoff. */
        safety_cfg_persist_verdict_t v = SAFETY_CFG_PERSIST_VERDICT_UNKNOWN;
        for (int waited = 0;; waited += SAFETY_CFG_PERSIST_POLL_MS) {
            bool diag_ever = false;
            uint8_t diag_flags = 0u;
            uint32_t diag_count = 0u;
            if (safety_link_get_diag_flags(link, &diag_ever, &diag_flags, &diag_count) == ESP_OK) {
                /* Item 5 (F3 limitation): the cached DIAG may PREDATE the commit, and a
                 * pre-commit DIAG with VOLATILE_DIRTY clear would read as PERSISTED. A
                 * blocking caller therefore only believes a DIAG applied after the commit
                 * was sent (diag_applied advanced). The poll-task caller cannot wait for
                 * one and keeps judging the cached DIAG once (its documented limit: it
                 * must not delay a ceiling raise, which the Pico may never hold tighter). */
                bool fresh = nonblocking_refetch || (int32_t)(diag_count - diag_applied_before_commit) > 0;
                v = fresh ? safety_cfg_persist_verdict(diag_ever, diag_flags)
                          : SAFETY_CFG_PERSIST_VERDICT_UNKNOWN;
            }
            if (v == SAFETY_CFG_PERSIST_VERDICT_PERSISTED || nonblocking_refetch ||
                waited >= SAFETY_CFG_PERSIST_WAIT_MS) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(SAFETY_CFG_PERSIST_POLL_MS));
        }
        if (v != SAFETY_CFG_PERSIST_VERDICT_PERSISTED && nonblocking_refetch) {
            /* LOW-5 (safety-link fix batch 2): this caller cannot wait, so the
             * DIAG it judged may predate the commit. Say that, rather than
             * claiming the Pico refused the persist (an unarmed board that did
             * persist read as "expected while ARMED"). The next pass re-judges. */
            snprintf(reason_out, reason_cap,
                     "persist not yet confirmed: the latest DIAG may predate this commit (non-blocking "
                     "caller cannot wait for the next one); re-judged on the next pass");
            return false;
        }
        if (v != SAFETY_CFG_PERSIST_VERDICT_PERSISTED) {
            snprintf(reason_out, reason_cap,
                     v == SAFETY_CFG_PERSIST_VERDICT_STILL_DIRTY
                         ? "the safety processor reads back the submitted values but still reports them "
                           "UNSAVED (RAM differs from flash; a persistent write is refused while ARMED unless heat is confirmed off) "
                           "-- NOT persisted, will revert on a Pico reboot"
                         : "the safety processor reads back the submitted values but this board has no "
                           "DIAG to confirm they reached flash -- treating the write as UNCONFIRMED");
            return false;
        }
    }
    return true;
}

/* kilnlink_commit_config_reject_reason_t -> a short human phrase, for
 * safety_cfg_write_apply_pairs()'s rejection message below. Matches the wording
 * config_params.h's config_params_reject_reason_t doc comment and
 * kilnlink_commit_config_rejected.h's own reason enum use to describe each
 * case -- kept here, not in a shared header, for the same "ESP web surface
 * owns its own wording" split safety_trip_words.h's own comment documents
 * for the LCD/web trip-reason tables (this one just has one caller instead
 * of two). */
static const char *commit_reject_reason_words(uint8_t reason)
{
    switch (reason) {
    case KILNLINK_COMMIT_CONFIG_REJECT_RANGE: return "value out of range";
    case KILNLINK_COMMIT_CONFIG_REJECT_CONTRADICTION: return "contradicts another staged field";
    case KILNLINK_COMMIT_CONFIG_REJECT_ARMED: return "relay is ARMED -- config writes are refused while ARMED and heat is not confirmed off";
    case KILNLINK_COMMIT_CONFIG_REJECT_STORAGE: return "the safety processor's flash write failed";
    /* 2026-09-15 (Opus adversarial re-review, F1): these two reject reasons
     * (link_task.c's tc_type heat-safety gate) existed on the wire since
     * a2384dd5 with no ESP-side case here, so they fell to the generic
     * default below -- readable as "unrecognised reason" instead of the
     * correct, actionable sentence. Both sentences deliberately contain
     * "ARMED" so the commissioning page's /ARMED/i match
     * (commissioning_shared.js, safety_commissioning_page.html) recognises
     * them as ARMED-family refusals too. */
    case KILNLINK_COMMIT_CONFIG_REJECT_ARMED_HEAT_ON:
        return "relay is ARMED and heat is on right now -- turn heat off and retry";
    case KILNLINK_COMMIT_CONFIG_REJECT_ARMED_HEAT_UNKNOWN:
        return "relay is ARMED and heat state is not currently known -- retry once it is";
    /* 2026-09-15 (Opus adversarial re-review, F2): the N4 "mixed change
     * while ARMED" sentence (config_store_flash.c) never reached the wire
     * until this reason existed -- see kilnlink_commit_config_rejected.h's
     * own comment on this value. */
    case KILNLINK_COMMIT_CONFIG_REJECT_ARMED_MIXED:
        return "relay is ARMED and this change also modifies field(s) other than "
               "thermocouple type -- only thermocouple type may change while ARMED";
    case KILNLINK_COMMIT_CONFIG_REJECT_ARMED_NEEDS_ERASE:
        return "relay is ARMED and this write needs a flash erase that would stall the "
               "safety core -- disarm and retry";
    default: return "refused (unrecognised reason)";
    }
}

/* 2026-09-10 opus review finding: safety_ceiling_sync.c's reconcile backoff
 * used to classify a refusal by `strstr(reason, "ARMED")` against the
 * human-readable sentence above -- wrong on multiple counts (see
 * safety_ceiling_policy.h's block comment on the backoff for the full
 * list). The fix is to classify from the NUMERIC reject reason directly,
 * whenever it is actually known, and report SAFETY_CEILING_REFUSAL_OTHER
 * (never a guessed ARMED) whenever it is not. This is the one place that
 * numeric code exists on this side of the link -- reuse it, do not
 * re-derive a classification from prose anywhere else. */
/* 2026-09-15 review (review_divergence_fixes_b2e7017f_2026-09-15.md,
 * HIGH 2): the armed-refusal timestamp this handler records now lives in
 * safety_cfg_store (safety_cfg_store_note_armed_refusal() /
 * _recent_armed_refusal()) -- see item G in
 * review_divergence_wiring_60d6552f_2026-09-15.md for why it moved out of
 * this file. It is still set ONLY by commissioning_post_handler below, the
 * operator-facing entry point this is meant to explain -- not by every
 * internal safety_cfg_write_apply_pairs()/confirm_commit_landed() caller (e.g.
 * safety_ceiling_sync.c's own ceiling-raise retries back off on ARMED as a
 * matter of course and must not spuriously claim to explain an unrelated
 * standing-field mismatch). */

static safety_ceiling_refusal_class_t reject_reason_to_refusal_class(uint8_t reason)
{
    switch (reason) {
    case KILNLINK_COMMIT_CONFIG_REJECT_ARMED: return SAFETY_CEILING_REFUSAL_ARMED;
    case KILNLINK_COMMIT_CONFIG_REJECT_STORAGE: return SAFETY_CEILING_REFUSAL_STORAGE;
    case KILNLINK_COMMIT_CONFIG_REJECT_RANGE: return SAFETY_CEILING_REFUSAL_RANGE;
    case KILNLINK_COMMIT_CONFIG_REJECT_CONTRADICTION: return SAFETY_CEILING_REFUSAL_CONTRADICTION;
    /* 2026-09-15 (Opus adversarial re-review, F1): both are ARMED-family
     * refusals (the tc_type heat-safety gate refusing while ARMED for a
     * more specific reason than the plain ARMED case) -- classify them
     * that way so safety_ceiling_reconcile_record_result() uses the ARMED
     * fixed backoff instead of the generic OTHER retry backoff, which
     * otherwise retries sooner than intended. */
    case KILNLINK_COMMIT_CONFIG_REJECT_ARMED_HEAT_ON: return SAFETY_CEILING_REFUSAL_ARMED;
    case KILNLINK_COMMIT_CONFIG_REJECT_ARMED_HEAT_UNKNOWN: return SAFETY_CEILING_REFUSAL_ARMED;
    case KILNLINK_COMMIT_CONFIG_REJECT_ARMED_MIXED: return SAFETY_CEILING_REFUSAL_ARMED;
    case KILNLINK_COMMIT_CONFIG_REJECT_ARMED_NEEDS_ERASE: return SAFETY_CEILING_REFUSAL_ARMED;
    default: return SAFETY_CEILING_REFUSAL_OTHER;
    }
}

/* Stages every pair via safety_link_send_set_param(), then (if `commit`)
 * sends COMMIT_CONFIG. Writes a human-readable outcome into reason_out
 * (always NUL-terminated if reason_cap > 0) and returns true only if every
 * stage succeeded AND (if requested) the commit was ACKed and ACCEPTED.
 *
 * COMMISSIONING.md sec 3.1 asks this endpoint to "name the offending field
 * and the rule it broke" on rejection -- SAFETY_CMD_COMMIT_CONFIG_REJECTED
 * (0x20) now carries exactly that (ROADMAP.md loose end, closed): a REJECTED
 * commit is no longer indistinguishable from an ACCEPTED one at this layer.
 * safety_link_send_commit_config()'s out_rejected/out_param_id/out_reason
 * report it; this function turns the param_id back into a field NAME via
 * safety_cfg_store_lookup() (the same table safety_cfg_store.c's ESP-side
 * cache uses) and the reason code into words via commit_reject_reason_words()
 * above, then reports both -- never "sent, awaiting confirmation" for a
 * rejection this build can now actually see. A param_id this build's own
 * table does not recognise (KILNLINK_COMMIT_CONFIG_REJECTED_NO_PARAM_ID, or
 * a real id from a newer Pico this ESP predates) falls back to reporting the
 * numeric id, same "refused individually... reported by numeric id" fallback
 * the unknown-id case just below already uses. */
/* param 0x0212 (estop_active_level) -- see safety_cfg_store.h's table entry
 * and discrete_pin_policy.h. A successful commit that includes this param
 * must invalidate any standing E-stop bench-verification record
 * (estop_verification.h): the operator's confirmation was made against a
 * specific polarity, and a re-send of this param -- even one that ends up
 * setting the SAME value -- is grounds to distrust a verification made
 * before this ESP can prove which polarity it was against. */
#define SAFETY_PARAM_ID_ESTOP_ACTIVE_LEVEL 0x0212u


/* CT setup "staged values left on the Pico" latch. The link has no discard-staged command, and an unstage of a param
 * the Pico never committed cannot restore "unset" (SET_PARAM of the 0xFF placeholder is refused). When CT setup
 * cannot back out its staged values, every other COMMIT_CONFIG writer would commit them, so they are refused until
 * the Pico's boot_id changes (the Pico also drops its staging on a new ESP session). CT setup itself may run again:
 * it restages every id of its plan and a successful commit consumes whatever was staged, clearing the latch. */
static const SafetyLinkClass *s_ct_latch_link;
static uint8_t s_ct_latch_boot_id;
static bool s_ct_latch_set;

void safety_cfg_write_ct_staged_latch_set(SafetyLinkClass *link)
{
    if (!link) {
        return;
    }
    s_ct_latch_link = link;
    s_ct_latch_boot_id = link->pico_boot_id;
    s_ct_latch_set = true;
}

void safety_cfg_write_ct_staged_latch_clear(void)
{
    s_ct_latch_set = false;
    s_ct_latch_link = NULL;
}

/* KCFG-STALE: sample the DIAG apply counter BEFORE a COMMIT_CONFIG, then ask whether a DIAG applied after it
 * reports the config persisted. A cached DIAG that predates the commit is never believed. Blocking: waits up to
 * SAFETY_CFG_PERSIST_WAIT_MS for the next DIAG (sweep task context only, never the poll task). */
uint32_t safety_cfg_write_diag_mark(SafetyLinkClass *link)
{
    bool ever = false;
    uint8_t flags = 0u;
    uint32_t count = 0u;
    if (link) {
        (void)safety_link_get_diag_flags(link, &ever, &flags, &count);
    }
    return count;
}

bool safety_cfg_write_diag_persisted_since(SafetyLinkClass *link, uint32_t mark)
{
    for (int waited = 0; link; waited += SAFETY_CFG_PERSIST_POLL_MS) {
        bool ever = false;
        uint8_t flags = 0u;
        uint32_t count = 0u;
        if (safety_link_get_diag_flags(link, &ever, &flags, &count) == ESP_OK && (int32_t)(count - mark) > 0) {
            return safety_cfg_persist_verdict(ever, flags) == SAFETY_CFG_PERSIST_VERDICT_PERSISTED;
        }
        if (waited >= SAFETY_CFG_PERSIST_WAIT_MS) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(SAFETY_CFG_PERSIST_POLL_MS));
    }
    return false;
}

bool safety_cfg_write_ct_staged_latched(void)
{
    if (!s_ct_latch_set) {
        return false;
    }
    if (s_ct_latch_link && s_ct_latch_link->pico_boot_id != s_ct_latch_boot_id) {
        safety_cfg_write_ct_staged_latch_clear();
        return false;
    }
    return true;
}

const char *safety_cfg_write_ct_staged_latch_text(void)
{
    return "CT values are still staged on the safety processor. Run CT setup again, or power-cycle the kiln to "
           "discard them.";
}

/* apply_pairs_core option bits (one word, not two bools: its frame is on a tight stack ceiling). */
#define APPLY_OPT_CT_SETUP 0x1u
#define APPLY_OPT_REFRESH_SLOT 0x2u

/* KCFG-STALE: kept out of apply_pairs_core's own frame (its stack ceilings in check_all_task_stack_budgets are tight). */
#if defined(__GNUC__)
#define KCFG_NOINLINE __attribute__((noinline))
#else
#define KCFG_NOINLINE
#endif
/* LOW-2: true only if EVERY committed id still reads back set to exactly the value SUBMITTED. The same
 * comparator confirm_commit_landed() used (param_value_equal), re-run at record time, because the persisted-DIAG
 * wait between the confirm and the record leaves a window (up to SAFETY_CFG_PERSIST_WAIT_MS) in which another
 * writer could move the cache; the service's live == recorded compare would then accept a value that is not ours. */
static KCFG_NOINLINE bool pairs_still_match_cache(const safety_cfg_post_pair_t *pairs, int n_pairs)
{
    for (int i = 0; i < n_pairs; i++) {
        uint8_t type = 0;
        const char *name = NULL;
        kilnlink_param_value_t sent;
        bool ok = safety_cfg_store_lookup(pairs[i].param_id, &type, &name) &&
                  safety_cfg_write_parse_value_for_type(pairs[i].value_text, type, &sent);
        if (ok) {
            ok = false;
            const size_t count = safety_cfg_store_param_count();
            for (size_t j = 0; j < count; j++) {
                safety_cfg_param_t row;
                if (safety_cfg_store_get_by_index(j, &row) && row.param_id == pairs[i].param_id) {
                    ok = row.set && param_value_equal(type, &row.value, &sent);
                    break;
                }
            }
        }
        if (!ok) {
            static uint32_t s_warned;
            if ((s_warned++ & 0xFu) == 0u) { /* rate-limited: first, then every 16th */
                ESP_LOGW("safety_cfg_write", "slot refresh skipped: param 0x%04X changed after the confirm",
                         (unsigned)pairs[i].param_id);
            }
            return false;
        }
    }
    return true;
}

static KCFG_NOINLINE void record_slot_refresh(const safety_cfg_post_pair_t *pairs, int n_pairs)
{
    if (!pairs_still_match_cache(pairs, n_pairs)) {
        return; /* record nothing for this commit */
    }
    for (int i = 0; i < n_pairs; i++) {
        const uint16_t id = pairs[i].param_id;
        kiln_cfg_store_refresh_active_pico_half(&id, 1);
    }
}

/* Just before COMMIT_CONFIG is sent: lets the store prove its dependents snapshot is still the pre-commit state
 * (see kiln_cfg_store_refresh_note_commit_send()). Out of apply_pairs_core's own frame like record_slot_refresh. */
static KCFG_NOINLINE void note_commit_send(unsigned opts, bool volatile_install)
{
    if ((opts & APPLY_OPT_REFRESH_SLOT) != 0u && !volatile_install) {
        kiln_cfg_store_refresh_note_commit_send();
    }
}

/* `out_class` (may be NULL) receives the machine-readable refusal
 * classification whenever this returns false -- 2026-09-10 opus review
 * finding, same contract as confirm_commit_landed()'s own out_class.
 * Defaults to SAFETY_CEILING_REFUSAL_OTHER at entry (correct for every
 * failure path here except a directly-observed COMMIT_CONFIG_REJECTED
 * reply, which knows its numeric reason for certain and overrides it via
 * reject_reason_to_refusal_class() -- no guessing involved either way).
 *
 * `nonblocking_refetch` is threaded straight through to confirm_commit_
 * landed() -- see that function's own doc comment for the rule. Every
 * httpd-worker call site in this file goes through the safety_cfg_write_apply_pairs()
 * wrapper just below, which always passes false (unchanged blocking
 * behaviour); only safety_cfg_write_set_and_confirm_f32() (the ceiling-
 * reconcile writer, called from safety_poll_task) calls this function
 * directly with true.
 *
 * `volatile_install` (item 15, added 2026-09-14): when true, the commit leg
 * sends SAFETY_CMD_APPLY_CONFIG_VOLATILE (0x2D) instead of COMMIT_CONFIG --
 * installs into the Pico's live RAM record, never reaches flash. The Pico
 * refuses it (REJECT_ARMED on the wire) only while heat is POSSIBLE and the
 * install changes a trip-relevant field; an idle, de-energized board accepts it.
 * confirm_commit_landed() below only requires the DIAG volatile-dirty bit clear for a
 * PERSISTENT commit (F3); the value comparison needs no changes for this:
 * it only ever forces a live GET_CONFIG_PAGE re-fetch and compares values,
 * which is identical regardless of which command produced the live state.
 * Every existing caller passes false (unchanged behaviour); only kiln_cfg_
 * swap.c's swap-transaction callers (routed through safety_cfg_http_set_
 * and_confirm_f32_volatile()/apply_package_and_confirm(..., true, ...))
 * pass true. */
static bool apply_pairs_core_inner(SafetyLinkClass *link, const safety_cfg_post_pair_t *pairs, int n_pairs,
                              bool commit, bool volatile_install, char *reason_out, size_t reason_cap,
                              safety_ceiling_refusal_class_t *out_class, bool nonblocking_refetch, unsigned opts,
                              bool *acked_out)
{
    if (out_class) {
        *out_class = SAFETY_CEILING_REFUSAL_OTHER;
    }
    if (acked_out) {
        *acked_out = false;
    }
    if (!link) {
        snprintf(reason_out, reason_cap, "safety link not available on this board");
        return false;
    }
    if (commit && (opts & APPLY_OPT_CT_SETUP) == 0u && safety_cfg_write_ct_staged_latched()) {
        /* Nothing is staged by this call: a commit now would also commit the CT values left staged. */
        snprintf(reason_out, reason_cap, "%s", safety_cfg_write_ct_staged_latch_text());
        return false;
    }
    for (int i = 0; i < n_pairs; i++) {
        uint8_t type = 0;
        const char *name = NULL;
        if (!safety_cfg_store_lookup(pairs[i].param_id, &type, &name)) {
            /* COMMISSIONING.md sec 2: "unknown ids are refused individually
             * and named in the reply, rather than the whole transfer
             * failing" -- this IS that per-id refusal, reported by numeric
             * id since this build's table has no name for it. */
            snprintf(reason_out, reason_cap, "unknown parameter id %u", (unsigned)pairs[i].param_id);
            return false;
        }
        kilnlink_param_value_t value;
        if (!safety_cfg_write_parse_value_for_type(pairs[i].value_text, type, &value)) {
            snprintf(reason_out, reason_cap, "invalid value for %s (id %u)", name,
                     (unsigned)pairs[i].param_id);
            return false;
        }
        esp_err_t err = safety_link_send_set_param(link, pairs[i].param_id, type, value);
        if (err != ESP_OK) {
            snprintf(reason_out, reason_cap, "communication with the safety processor failed while "
                                              "staging %s (id %u): %s",
                     name, (unsigned)pairs[i].param_id, esp_err_to_name(err));
            return false;
        }
    }
    if (commit) {
        uint16_t reject_param_id = 0;
        uint8_t reject_reason = 0;
        bool rejected = false;
        uint32_t diag_applied_before_commit = 0u;
        note_commit_send(opts, volatile_install);
        esp_err_t err = volatile_install
                            ? safety_link_send_apply_config_volatile(link, &reject_param_id, &reject_reason, &rejected)
                            : safety_link_send_commit_config(link, &reject_param_id, &reject_reason, &rejected);
        {
            /* Review SL3-R2 A1: sampled AFTER the send. The send drains the inbox and applies DIAGs
             * that arrive inside its ~345 ms reply window; a DIAG built before the Pico processed the
             * COMMIT could otherwise advance the count past a pre-send baseline and read as
             * "post-commit". Only a DIAG applied after the send returns is believed. */
            bool ever_unused = false;
            uint8_t flags_unused = 0u;
            (void)safety_link_get_diag_flags(link, &ever_unused, &flags_unused, &diag_applied_before_commit);
        }
        if (err != ESP_OK) {
            snprintf(reason_out, reason_cap, "the safety processor did not acknowledge the commit "
                                              "(%s) -- values were staged but NOT written",
                     esp_err_to_name(err));
            return false;
        }
        if (acked_out && !rejected) {
            *acked_out = true; /* from here the Pico may have applied it: a later failure is "unconfirmed" */
        }
        if (!rejected) {
            /* M2 (LINKSIL): the commit changed the Pico's settings checksum; ask for its FW_VERSION so this board learns it. */
            safety_link_note_commit_acked(link);
        }
        if (rejected) {
            if (out_class) {
                /* Known for certain here (this is the direct, in-window
                 * reply -- no stash race involved), so this is the MORE
                 * reliable of the two classification sites in this file. */
                *out_class = reject_reason_to_refusal_class(reject_reason);
            }
            uint8_t reject_type = 0;
            const char *reject_name = NULL;
            if (reject_param_id != KILNLINK_COMMIT_CONFIG_REJECTED_NO_PARAM_ID &&
                safety_cfg_store_lookup(reject_param_id, &reject_type, &reject_name)) {
                snprintf(reason_out, reason_cap,
                         "commit rejected: %s (id %u) -- %s -- values were staged but NOT written",
                         reject_name, (unsigned)reject_param_id, commit_reject_reason_words(reject_reason));
            } else if (reject_param_id != KILNLINK_COMMIT_CONFIG_REJECTED_NO_PARAM_ID) {
                snprintf(reason_out, reason_cap,
                         "commit rejected: parameter id %u -- %s -- values were staged but NOT written",
                         (unsigned)reject_param_id, commit_reject_reason_words(reject_reason));
            } else {
                snprintf(reason_out, reason_cap, "commit rejected: %s -- values were staged but NOT written",
                         commit_reject_reason_words(reject_reason));
            }
            return false;
        }
        /* MED-3 / review LOW-C (fail closed): the commit was ACKed and not rejected, so
         * the Pico MAY have applied a new polarity whatever the read-back or the persisted
         * check below later says (a lost read-back reply is not proof the write did not
         * land). Invalidate the standing E-stop verification NOW, before any of those
         * checks can return early, and fail the POST if the record cannot be cleared
         * (estop_verification_clear() only returns ESP_OK once a read-back confirms it).
         * Fires on ANY ACKed commit of the param, same-value included (see
         * SAFETY_PARAM_ID_ESTOP_ACTIVE_LEVEL's comment). */
        for (int i = 0; i < n_pairs; i++) {
            if (pairs[i].param_id == SAFETY_PARAM_ID_ESTOP_ACTIVE_LEVEL) {
                esp_err_t clear_err = estop_verification_clear();
                if (clear_err != ESP_OK) {
                    snprintf(reason_out, reason_cap,
                             "estop_active_level commit was ACKed, but the E-stop verification record "
                             "could NOT be cleared (%s) -- re-run the bench procedure",
                             esp_err_to_name(clear_err));
                    if (out_class) {
                        *out_class = SAFETY_CEILING_REFUSAL_OTHER;
                    }
                    return false;
                }
                break;
            }
        }
        /* ESP_OK and not rejected within the reply window is NOT proof the write landed
         * (see confirm_commit_landed()'s header comment for the full audit trail) -- force
         * a live read-back before this function is allowed to report success. */
        if (!confirm_commit_landed(link, pairs, n_pairs, reason_out, reason_cap, out_class, nonblocking_refetch,
                                   /*require_persisted=*/!volatile_install, diag_applied_before_commit)) {
            safety_link_note_cfg_readback_owed(link); /* M2: an unconfirmed save is read back again until it is known */
            return false;
        }
        if ((opts & APPLY_OPT_REFRESH_SLOT) != 0u && !volatile_install) {
            /* KCFG-STALE: an OPERATOR-INTENT persistent commit by the ESP was confirmed by read-back and
             * persisted (confirm_commit_landed above, require_persisted). Owe the active kiln-config slot a
             * SELECTIVE refresh of exactly these ids (plus Pico-derived dependents). Records only. The
             * automatic ceiling reconcile, the swap and bench_preset pass refresh_slot=false. */
            /* The recorded value of each id was already proven equal to the value SENT: confirm_commit_landed()
             * above fails the write unless every pair reads back set to exactly the submitted value, so a cache
             * that differs from what was sent never reaches this line. */
            record_slot_refresh(pairs, n_pairs);
        }
    }
    if (out_class) {
        *out_class = SAFETY_CEILING_REFUSAL_NONE;
    }
    if (commit) {
        safety_cfg_write_ct_staged_latch_clear(); /* a landed commit consumed everything that was staged */
    }
    reason_out[0] = '\0';
    return true;
}

/* M3 (LINKSIL): staged values on the Pico are dropped when a save begins and whenever the ESP gives up on one before the commit was ACKed, so a lost COMMIT or SET_PARAM frame cannot leave edits that a later,
 * unrelated save commits. Best effort (the frame is a broadcast, twice): a lost discard is repaired by the next save's own discard. A save the Pico ACKed already cleared its staging. */
static void discard_staged_on_pico(SafetyLinkClass *link)
{
    kilnlink_param_value_t zero;
    memset(&zero, 0, sizeof(zero));
    for (int i = 0; i < 2; i++) {
        (void)safety_link_send_set_param(link, KILNLINK_SET_PARAM_DISCARD_STAGED_ID, KILNLINK_PARAM_TYPE_U8, zero);
    }
}

static bool apply_pairs_core(SafetyLinkClass *link, const safety_cfg_post_pair_t *pairs, int n_pairs,
                              bool commit, bool volatile_install, char *reason_out, size_t reason_cap,
                              safety_ceiling_refusal_class_t *out_class, bool nonblocking_refetch, unsigned opts,
                              bool *acked_out)
{
    /* M1 (LINKSIL review): a commit without values is an error, not a success, and it leaves what is staged alone: this
     * call stages nothing, and the discard below would drop the earlier values and still read back right (zero pairs
     * always match). Callers send their values in the same request as the commit. */
    if (link && commit && n_pairs == 0 && (opts & APPLY_OPT_CT_SETUP) == 0u) {
        snprintf(reason_out, reason_cap, "a commit needs its values in the same request; nothing was committed and anything staged earlier was kept");
        if (out_class) {
            *out_class = SAFETY_CEILING_REFUSAL_OTHER;
        }
        if (acked_out) {
            *acked_out = false;
        }
        return false;
    }
    const bool owns_staging = link && commit && (opts & APPLY_OPT_CT_SETUP) == 0u && !safety_cfg_write_ct_staged_latched();
    bool acked_local = false;
    if (owns_staging) {
        discard_staged_on_pico(link);
    }
    const bool ok = apply_pairs_core_inner(link, pairs, n_pairs, commit, volatile_install, reason_out, reason_cap, out_class,
                                           nonblocking_refetch, opts, &acked_local);
    if (acked_out) {
        *acked_out = acked_local;
    }
    if (owns_staging && !ok && !acked_local) {
        discard_staged_on_pico(link);
    }
    return ok;
}

static bool apply_pairs_ex(SafetyLinkClass *link, const safety_cfg_post_pair_t *pairs, int n_pairs,
                            bool commit, bool volatile_install, char *reason_out, size_t reason_cap,
                            safety_ceiling_refusal_class_t *out_class, bool nonblocking_refetch)
{
    return apply_pairs_core(link, pairs, n_pairs, commit, volatile_install, reason_out, reason_cap, out_class,
                            nonblocking_refetch, /*opts=*/0u, NULL);
}

bool safety_cfg_write_apply_pairs_ct_setup(SafetyLinkClass *link, const safety_cfg_post_pair_t *pairs, int n_pairs,
                                           char *reason_out, size_t reason_cap,
                                           safety_ceiling_refusal_class_t *out_class, bool *acked_out)
{
    kiln_cfg_store_refresh_snapshot_dependents(); /* pre-commit dependents (kept out of apply_pairs_core's frame) */
    return apply_pairs_core(link, pairs, n_pairs, /*commit=*/true, /*volatile_install=*/false, reason_out, reason_cap,
                            out_class, /*nonblocking_refetch=*/false, /*opts=*/APPLY_OPT_CT_SETUP | APPLY_OPT_REFRESH_SLOT, acked_out);
}

/* Every httpd-worker call site in this file calls THIS wrapper, unchanged --
 * always the blocking refetch (nonblocking_refetch=false), same behaviour
 * as before apply_pairs_ex() existed. */
bool safety_cfg_write_apply_pairs(SafetyLinkClass *link, const safety_cfg_post_pair_t *pairs, int n_pairs,
                         bool commit, char *reason_out, size_t reason_cap,
                         safety_ceiling_refusal_class_t *out_class)
{
    if (commit) {
        kiln_cfg_store_refresh_snapshot_dependents(); /* pre-commit dependents (kept out of apply_pairs_core's frame) */
    }
    return apply_pairs_core(link, pairs, n_pairs, commit, /*volatile_install=*/false, reason_out, reason_cap,
                            out_class, /*nonblocking_refetch=*/false, /*opts=*/APPLY_OPT_REFRESH_SLOT, NULL);
}

/* Public single-field stage+commit+confirm wrapper -- owner request
 * 2026-09-10 ("if i change the max temp in the web gui it should change it
 * in the pico too."). safety_ceiling_sync.c (zones_http_post.c's helper)
 * uses this as the `safety_ceiling_writer_fn` callback for abs_max_temp_c
 * (param id 0x0104): it needs exactly this file's safety_cfg_write_apply_pairs()/confirm_
 * commit_landed() machinery -- stage, commit, and a live read-back that
 * proves the value actually landed, not merely that it was ACKed within the
 * reply window -- and does not deserve a second implementation of any of
 * that. Declared in safety_cfg_http.h.
 *
 * Single pair, always committed (`commit=true` is unconditional -- there is
 * no legitimate reason to stage this field without committing it). Reports
 * failure (including the ARMED refusal, verbatim via commit_reject_reason_
 * words()) through `reason_out`/`reason_cap` exactly like every other
 * caller of safety_cfg_write_apply_pairs() in this file. */
bool safety_cfg_write_set_and_confirm_f32(SafetyLinkClass *link, uint16_t param_id, float value,
                                          char *reason_out, size_t reason_cap,
                                          safety_ceiling_refusal_class_t *out_class)
{
    if (out_class) {
        *out_class = SAFETY_CEILING_REFUSAL_OTHER;
    }
    if (!reason_out || reason_cap == 0) {
        return false;
    }
    safety_cfg_post_pair_t pair;
    pair.param_id = param_id;
    snprintf(pair.value_text, sizeof(pair.value_text), "%.9g", (double)value);
    /* nonblocking_refetch=true -- this is the ceiling-reconcile writer,
     * called from safety_poll_task (safety_ceiling_sync.c), never from an
     * httpd worker. See confirm_commit_landed()'s doc comment for the rule
     * this must never violate: safety_poll_task may not block on
     * s_store_lock behind an httpd commissioning POST. */
    return apply_pairs_ex(link, &pair, 1, /*commit=*/true, /*volatile_install=*/false, reason_out, reason_cap,
                           out_class, /*nonblocking_refetch=*/true);
}

/* LOW-5 (safety-link fix batch 2): blocking, persisting sibling of
 * safety_cfg_write_set_and_confirm_f32() for kiln_cfg_swap.c's step-13 flash
 * fallback. That runs on the swap's own worker, so it CAN wait for the next
 * DIAG (SAFETY_CFG_PERSIST_WAIT_MS) and judge CONFIG_VOLATILE_DIRTY fresh;
 * the nonblocking variant cannot and reports "unconfirmed" for a DIAG that
 * predates the commit. Never call from safety_poll_task. */
bool safety_cfg_write_set_and_confirm_f32_blocking(SafetyLinkClass *link, uint16_t param_id, float value,
                                                   char *reason_out, size_t reason_cap,
                                                   safety_ceiling_refusal_class_t *out_class)
{
    if (out_class) {
        *out_class = SAFETY_CEILING_REFUSAL_OTHER;
    }
    if (!reason_out || reason_cap == 0) {
        return false;
    }
    safety_cfg_post_pair_t pair;
    pair.param_id = param_id;
    snprintf(pair.value_text, sizeof(pair.value_text), "%.9g", (double)value);
    return apply_pairs_ex(link, &pair, 1, /*commit=*/true, /*volatile_install=*/false, reason_out, reason_cap,
                           out_class, /*nonblocking_refetch=*/false);
}

/* See this function's own doc comment in safety_cfg_http.h -- kiln_cfg_
 * swap.c's step 4 (raise-first) is the ONLY intended caller. Always blocking
 * (nonblocking_refetch=false): this always runs from a swap's own dedicated
 * worker task (see kiln_cfg_swap.h's TASK PLACEMENT note), never from
 * safety_poll_task, so the rule that function's doc comment states does not
 * apply here. */
bool safety_cfg_write_set_and_confirm_f32_volatile(SafetyLinkClass *link, uint16_t param_id, float value,
                                                   char *reason_out, size_t reason_cap,
                                                   safety_ceiling_refusal_class_t *out_class)
{
    if (out_class) {
        *out_class = SAFETY_CEILING_REFUSAL_OTHER;
    }
    if (!reason_out || reason_cap == 0) {
        return false;
    }
    safety_cfg_post_pair_t pair;
    pair.param_id = param_id;
    snprintf(pair.value_text, sizeof(pair.value_text), "%.9g", (double)value);
    return apply_pairs_ex(link, &pair, 1, /*commit=*/true, /*volatile_install=*/true, reason_out, reason_cap,
                           out_class, /*nonblocking_refetch=*/false);
}

/* 2026-11-29: ct_topology (0x031F) follows the Pico's committed zone_ct_channel map
 * (0x0320-0x0322): every write the Pico re-derives ct_topology from that map, so a
 * topology submitted alone is silently projected back (identity {0,1,2} -> 0, anything
 * else -> 1) and the read-back fails. Pair the map with the topology: 0 -> {0,1,2},
 * 1 -> {2,2,2}. A caller-supplied map wins; one that contradicts the topology is refused
 * (-1 + msg). Returns the new pair count. */
int safety_cfg_write_pair_ct_topology(safety_cfg_post_pair_t *pairs, int n, int cap, char *msg, size_t msg_cap)
{
    int topo_i = -1;
    int map_given = 0;
    for (int i = 0; i < n; i++) {
        if (pairs[i].param_id == 0x031Fu) {
            topo_i = i;
        } else if (pairs[i].param_id >= 0x0320u && pairs[i].param_id <= 0x0322u) {
            map_given++;
        }
    }
    if (topo_i < 0) {
        return n;
    }
    const char *tv = pairs[topo_i].value_text;
    int topo = (strcmp(tv, "0") == 0) ? 0 : (strcmp(tv, "1") == 0) ? 1 : -1;
    if (topo < 0) {
        return n; /* out of range: the range check / Pico rejects it, not us */
    }
    if (map_given == 0) {
        if (n + 3 > cap) {
            snprintf(msg, msg_cap, "too many pairs to add the zone_ct_channel map that ct_topology requires");
            return -1;
        }
        for (int z = 0; z < 3; z++) {
            pairs[n].param_id = (uint16_t)(0x0320u + z);
            snprintf(pairs[n].value_text, sizeof(pairs[n].value_text), "%d", topo == 0 ? z : 2);
            n++;
        }
        return n;
    }
    /* Explicit map: it must agree with the topology (identity <=> per-zone). */
    int ch[3] = { -1, -1, -1 };
    for (int i = 0; i < n; i++) {
        if (pairs[i].param_id >= 0x0320u && pairs[i].param_id <= 0x0322u) {
            ch[pairs[i].param_id - 0x0320u] = atoi(pairs[i].value_text);
        }
    }
    bool identity = (ch[0] == 0 && ch[1] == 1 && ch[2] == 2);
    if (map_given < 3 || identity != (topo == 0)) {
        snprintf(msg, msg_cap,
                 "ct_topology (id 799) = %d contradicts the submitted zone_ct_channel (ids 800-802) = {%d,%d,%d}; "
                 "ct_topology follows the map (identity {0,1,2} = per-zone, anything else = summed) -- submit all "
                 "three channels consistent with the topology",
                 topo, ch[0], ch[1], ch[2]);
        return -1;
    }
    return n;
}

/* Public bulk stage+commit+confirm wrapper -- docs/KILN_PROFILES_PLAN.md
 * item 5 (kiln_cfg_swap.c), built for the two-processor apply transaction's
 * step 6 ("PUSH the Pico half ... all 68 params staged via the existing
 * batched safety_cfg_write_apply_pairs()/confirm_commit_landed() machinery"). Reuses
 * apply_pairs_ex() verbatim -- no second write path.
 *
 * DELIBERATELY EXCLUDES the ceiling field (SAFETY_PARAM_ID_ABS_MAX_TEMP_C,
 * 0x0104) from the bulk push, always, regardless of its value in `pkg` --
 * kiln_cfg_swap.c drives that one field itself through safety_ceiling_
 * sync_guard_raise()/_apply_lower(), because the owner's "never a window
 * where the Pico's ceiling is below the ESP's" rule needs it ordered
 * relative to the ESP-side commit, which this bulk call has no visibility
 * into. Skips any entry without KILN_PKG_PARAM_FLAG_SET (never fetched on
 * the side that captured `pkg` -- nothing to push, not a fabricated 0/false,
 * same "set" discipline COMMISSIONING.md sec 3.1 states for the wire
 * itself).
 *
 * ITEM 15 LANDED 2026-09-14: `volatile_install` selects which command this
 * function's forced commit sends -- true for SAFETY_CMD_APPLY_CONFIG_
 * VOLATILE (0x2D, installs into the Pico's live RAM record, never reaches flash;
 * refused only while heat is possible and a trip-relevant field changes), false for the original COMMIT_CONFIG ->
 * config_store_write_ex() flash path (refused while the Pico is ARMED unless
 * heat is confirmed off). kiln_cfg_swap.c passes true for the swap's own forward
 * push and rollback-restore (the owner's "Pico never leaves ARMED" rule)
 * and false only for its own best-effort, allowed-to-fail flash-fallback
 * persist step run after a swap has already verified -- see docs/audits/
 * kiln_swap_volatile_wiring_2026-09-14.md for the full ordering. */
bool safety_cfg_write_apply_package_and_confirm(SafetyLinkClass *link, const kiln_pkg_safety_t *pkg,
                                                bool volatile_install,
                                                char *reason_out, size_t reason_cap,
                                                safety_ceiling_refusal_class_t *out_class)
{
    if (out_class) {
        *out_class = SAFETY_CEILING_REFUSAL_OTHER;
    }
    if (!reason_out || reason_cap == 0) {
        return false;
    }
    if (!pkg) {
        snprintf(reason_out, reason_cap, "no package to push");
        return false;
    }
    if (pkg->count > SAFETY_CFG_POST_MAX_PAIRS) {
        snprintf(reason_out, reason_cap, "package has %u params, this build's bulk-push buffer holds %u",
                 (unsigned)pkg->count, (unsigned)SAFETY_CFG_POST_MAX_PAIRS);
        return false;
    }
    /* static, not stack -- SAFETY_CFG_POST_MAX_PAIRS (68) * sizeof(safety_
     * cfg_post_pair_t) is a few KB, and this file's httpd handlers already
     * avoid exactly this class of large local (see build_commissioning_
     * json()'s own EXT_RAM_BSS_ATTR scratch buffer comment above). The
     * transaction this feeds is single-flight by construction
     * (kiln_cfg_swap.c serializes swaps through kiln_cfg_store_lock()'s
     * generation check), so a single process-wide scratch buffer is safe --
     * it is never touched by two callers at once. */
    static EXT_RAM_BSS_ATTR safety_cfg_post_pair_t s_bulk_pairs[SAFETY_CFG_POST_MAX_PAIRS];
    int n = 0;
    for (uint16_t i = 0; i < pkg->count; i++) {
        const kiln_pkg_pico_param_t *e = &pkg->entries[i];
        if (e->param_id == SAFETY_PARAM_ID_ABS_MAX_TEMP_C) {
            continue;
        }
        if (!(e->flags & KILN_PKG_PARAM_FLAG_SET)) {
            continue;
        }
        s_bulk_pairs[n].param_id = e->param_id;
        switch (e->type) {
        case KILNLINK_PARAM_TYPE_BOOL:
        case KILNLINK_PARAM_TYPE_U8:
            snprintf(s_bulk_pairs[n].value_text, sizeof(s_bulk_pairs[n].value_text), "%u",
                     (unsigned)(e->value_bits & 0xFFu));
            break;
        case KILNLINK_PARAM_TYPE_U16:
            snprintf(s_bulk_pairs[n].value_text, sizeof(s_bulk_pairs[n].value_text), "%u",
                     (unsigned)(e->value_bits & 0xFFFFu));
            break;
        case KILNLINK_PARAM_TYPE_F32: {
            float f;
            memcpy(&f, &e->value_bits, sizeof(f));
            snprintf(s_bulk_pairs[n].value_text, sizeof(s_bulk_pairs[n].value_text), "%.9g", (double)f);
            break;
        }
        default:
            snprintf(reason_out, reason_cap, "package param id %u has an unknown wire type %u",
                     (unsigned)e->param_id, (unsigned)e->type);
            return false;
        }
        n++;
    }
    if (n == 0) {
        return true; /* nothing set to push -- not an error, just a no-op bulk write */
    }
    /* Older packages/backups carry ct_topology without the zone_ct_channel map; the Pico re-derives the
     * topology from the map, so pair them (a contradictory map refuses the whole push). */
    n = safety_cfg_write_pair_ct_topology(s_bulk_pairs, n, SAFETY_CFG_POST_MAX_PAIRS, reason_out, reason_cap);
    if (n < 0) {
        return false;
    }
    return apply_pairs_ex(link, s_bulk_pairs, n, /*commit=*/true, volatile_install, reason_out, reason_cap,
                           out_class, /*nonblocking_refetch=*/false);
}
