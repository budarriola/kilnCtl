// heat_enable -- the ONE place the normal firing paths ask the safety
// processor to permit heating (SAFETY_CMD_REQUEST_ENABLE, which is what
// closes K4 on the Pico), and the one place they give that permission back.
//
// Why this file exists (bug found 2026-08-29). Until now the ONLY callers of
// safety_link_request_enable() in the whole ESP firmware were
// danger_mode.c's manual diagnostics bypass and uart_bridge.c's raw
// safety_request_enable wire command. profile_executor.c and
// autotune_engine.c -- the two paths an operator actually fires or tunes a
// kiln with -- never called it at all. Both closed their own zone relay (K1
// via kiln_io_owner) and never asked SaftyFW to close K4, so no element
// current ever flowed on a normal run no matter how correct everything else
// was. Every live firing/autotune test in this repo's history measured a
// heater that was never energized, and read as "the kiln barely responds".
//
// The discipline this module enforces, copied deliberately from
// danger_mode.c (which got each of these right, one bug at a time):
//
//   1. CHECK the result. safety_link_request_enable(enable=true) returns
//      ESP_ERR_INVALID_STATE and sends NOTHING when the link is down
//      (safety_link.c). Treating that as success is how a module ends up
//      believing it asked for heat when it never did.
//   2. Track THIS side's own outstanding request. SAFETY_FLAG_ENABLED in the
//      cached status means "SaftyFW's relay_owner is ARMED", which is 1 on a
//      healthy Pico whether or not anyone ever asked for heat -- it is not an
//      answer to "did I request this".
//   3. Release unconditionally, best-effort, on EVERY exit. enable=false is
//      the fail-safe direction and safety_link.c always attempts it, link up
//      or down.
//
// And one property this module adds on top, because two independent
// claimants now exist: the request is refcounted by claimant, so an autotune
// releasing does not drop heat out from under a firing (they cannot overlap
// today -- relay_authority's heat-zone claim is exclusive -- but nothing in
// this file depends on that staying true).
//
// SAFETY ORDERING RULE, non-negotiable: releasing K4 is best-effort cleanup
// that happens AFTER the zone relay has already been de-energized. Nothing
// in here may ever gate, delay or fail a heater_output_force_off() /
// kiln_io_owner relay drop. Every caller calls force-off first and this
// second, and no caller checks this module's return value on the release
// path.
#ifndef KILNCTL_HEAT_ENABLE_H
#define KILNCTL_HEAT_ENABLE_H

#include <stdbool.h>
#include <stdint.h>

#include "safety_link.h"

#ifdef __cplusplus
extern "C" {
#endif

// Who is asking. Refcounted so the aggregate request is only released to the
// safety processor when the LAST holder lets go.
typedef enum {
    HEAT_ENABLE_CLAIMANT_PROFILE = 0,  // profile_executor.c, a firing
    HEAT_ENABLE_CLAIMANT_AUTOTUNE,     // autotune_engine.c, a step/relay test
    HEAT_ENABLE_CLAIMANT_CT_CAL,       // ct_guided_cal_http.c, the guided CT calibration's energized window
    HEAT_ENABLE_CLAIMANT_SWEEP,        // zones_current_sweep_engine.c, the zones-page current sweep's per-zone energize
    HEAT_ENABLE_CLAIMANT_COUNT
} heat_enable_claimant_t;

// Hands over the safety link handle. Call once at boot, next to
// danger_mode_init(). `safety_or_null` may be a link that failed to
// initialize -- safety_link_request_enable() refuses cleanly on one, same
// guarantee danger_mode_init() already relies on. Calling every other
// function in this file before this one is safe and answers "nothing
// requested".
void heat_enable_init(SafetyLinkClass *safety_or_null);

// Ask the safety processor to permit heating on behalf of `who`. Call at the
// moment a run actually commits to commanding heat -- not speculatively, and
// not once per control tick: a second acquire by an already-holding claimant
// while the request is granted sends nothing.
//
// Returns true only if a request is actually standing on the wire (either
// this call sent one and the link accepted it, or one was already granted).
// Returns false when the request could not be sent -- the link is down, or
// the safety handle is NULL. IMPORTANT: `who`'s claim is recorded EITHER
// WAY. That is deliberate:
//   - the matching heat_enable_release(who) on the caller's exit path still
//     tears the request down, rather than the failure leaving a claim the
//     caller thinks it does not hold;
//   - heat_enable_reconcile() below retries, so a link that comes back
//     mid-run gets the request it should have had.
// A false return is not a reason to refuse the run: both callers already
// refuse (autotune) or visibly report (profile_executor's
// heat_blocked/heat_block_sources, per zone) a down safety link through
// relay_authority, which is the same condition. It IS a reason to log
// loudly, which this function does.
bool heat_enable_acquire(heat_enable_claimant_t who);

// Release-epoch pair, added 2026-09-15 (review of 8813bedd, finding MEDIUM-5),
// and made to actually work 2026-09-16 -- as first committed it was inert, see
// heat_enable_release_backstop() above for the sample-then-spend ABA it missed
// and the stop-generation discriminator that closes it. Read "epoch" below as
// "stop generation": it counts real stop/pause/abort transitions of `who`,
// plus any idle-backstop tick that was itself the teardown.
//
// THE WINDOW THESE CLOSE. Every caller of acquire in this firmware decides to
// acquire while holding its OWN module lock (s_exec.lock / s_at.lock), then
// releases that lock and calls acquire unlocked -- it must, because acquire
// can block for seconds on the safety link and no module lock may be held
// across a blocking call. In that gap an operator halt can run the whole
// stop path, including heat_enable_release(). Plain heat_enable_acquire()
// would then re-set the claim bit for a run that no longer exists: K4
// requested on behalf of nobody, with heat_owner_active_decide()
// (safety_link_frames.c) reading the same mask and telling the Pico a heat
// owner is active to match. send_enable()'s orphaned-request check cannot
// catch this -- the mask is non-zero by construction in that window; see its
// comment in heat_enable.c.
//
// USE: sample heat_enable_claim_epoch(who) WHILE STILL HOLDING your own lock
// (it takes only this module's own leaf mutex and never blocks on anything
// else, so the nesting is lock-order-safe), then pass it to
// heat_enable_acquire_since(who, epoch) after unlocking. If `who`'s claim was
// released in between, the acquire REFUSES -- records nothing, sends nothing,
// logs loudly -- instead of resurrecting the claim. The caller's own exit
// path has already run by then, so there is nothing left for it to undo.
//
// Scoped PER CLAIMANT on purpose: a single global epoch would let an
// unrelated autotune release refuse a legitimate firing start, leaving a run
// heating with K4 never requested -- worse than the window being closed.
//
// heat_enable_acquire() above is now exactly acquire_since() with a
// just-sampled epoch, i.e. an explicit opt-out of the check. That is correct
// for any caller not carrying a decision made earlier under another lock.
uint32_t heat_enable_claim_epoch(heat_enable_claimant_t who);
bool heat_enable_acquire_since(heat_enable_claimant_t who, uint32_t epoch);

// Give back `who`'s claim. Best-effort and unconditional: safe to call when
// `who` never held a claim (no-op, sends nothing), safe to call repeatedly
// (only the first one after a real claim sends anything), and safe to call
// with the link down (enable=false is always attempted -- see safety_link.h).
// Only the release of the LAST claimant sends REQUEST_ENABLE(false).
//
// Call AFTER the relays are already off. Never before, never instead.
//
// 2026-09-15: the actual SAFETY_CMD_REQUEST_ENABLE(false) wire exchange is
// NOT sent synchronously on this call's own stack any more (see
// heat_enable_service_pending_release() below) -- it is flagged here and
// drained off a task with real stack headroom. heat_enable_is_granted()/
// heat_enable_is_held() still flip synchronously, before this call returns,
// exactly as before; only the deep UART send is deferred.
void heat_enable_release(heat_enable_claimant_t who);

// The per-tick IDLE BACKSTOP form of the call above, added 2026-09-16 after a
// review found the release-epoch pair below did not actually close the window
// it was written for. Identical in every respect EXCEPT that it does not
// advance the stop generation when the claimant held nothing.
//
// WHY THE SPLIT EXISTS. The epoch below is the discriminator
// heat_enable_acquire_since() uses to refuse a claim that was torn down while
// the caller was between sampling and spending it. Until now it only advanced
// on a release that found the claimant's bit SET -- and at EVERY
// acquire_since() call site in this firmware the bit is CLEAR at the moment
// the epoch is sampled (profile_executor_run.c's fresh start has not acquired
// yet; profile_executor_status.c's resume follows a pause that already
// released; autotune_engine.c's two start paths likewise). So a stop landing
// inside the sample-then-spend window performed a release that advanced
// nothing, the stale epoch compared EQUAL, and the acquire RESURRECTED the
// claim: REQUEST_ENABLE(true) on the wire, and heat_owner_active_decide()
// (safety_link_frames.c) reporting a heat owner off the same held_mask -- both
// on behalf of a run that had already stopped.
//
// The obvious fix -- advance on every release -- is wrong on its own:
// profile_executor.c's and autotune_engine.c's task loops call release
// UNCONDITIONALLY on every tick they spend in a non-running state, as a
// backstop. Those ticks are not stops, and making them advance the generation
// would spuriously refuse a legitimate acquire that merely raced an idle tick.
//
// So the discriminator is "did a real stop/pause/abort transition happen", and
// the caller states it by choosing WHICH function to call:
//
//   heat_enable_release()          -- a real transition (halt, pause, abort,
//                                     guard trip, run completion). ALWAYS
//                                     advances the stop generation, held or
//                                     not.
//   heat_enable_release_backstop() -- the unconditional per-tick idle
//                                     backstop. Advances it only if the claim
//                                     really was held, i.e. only when that
//                                     tick was itself the teardown.
//
// The DEFAULT spelling is deliberately the safe one. A release site that is
// never classified keeps the always-advance behaviour, whose worst outcome is
// an acquire refused -- a run that does not get heat, and says so loudly.
// Defaulting the other way would silently reopen this hole. There are exactly
// two backstop call sites in the firmware (profile_executor.c's "state is not
// RUNNING" branch and autotune_engine.c's "not running" branch) and
// test_heat_enable.c pins that.
void heat_enable_release_backstop(heat_enable_claimant_t who);

// Drains one release owed to the wire, if any (no-op otherwise). Called once
// per loop iteration by safety_poll_task (safety_link_poll.c) -- the same
// pattern safety_link.h's reannounce_pending/boot_clear_pending use -- so the
// deep safety_link_request_enable(false) call this used to make on
// heat_enable_release()'s OWN caller's stack (profile_executor's 4096 B task,
// implicated in four recurring stack-smash panics, see
// docs/audits/profile_executor_coredump_2026-09-15.md) instead runs on
// safety_poll_task's 8192 B stack.
//
// A pending release is attempted, not silently dropped: (2026-09-15 review
// of 1c8d7f6e, finding LOW-5) an earlier version of this comment claimed a
// pending release "is never dropped" because the flag was cleared right
// before the send; that was true only in the sense of "attempted exactly
// once" -- a send that then FAILED left nothing queued to retry. The flag is
// now cleared only once the send actually succeeds, so a failure keeps the
// release queued and it is retried the next time this function runs (on
// target: safety_poll_task's next loop iteration, plus a second, independent
// chance from heat_enable_reconcile() -- see its own comment).
//
// heat_enable_acquire()/send_enable() also call this first, and then wait
// (bounded; see he_flush_release_blocking() in heat_enable.c) for both this
// flag and the in-flight-send window to clear before sending enable=true, so
// a re-enable can never race ahead of a release that has not gone out yet --
// including the window where a release has been PICKED UP by a servicer but
// its send has not yet returned (finding HIGH-1; the earlier version of this
// fix only guarded the "still flagged" case, not the "already picked up,
// mid-send" case, which is the one the review found a real reorder through).
// Safe to call with no module lock held (and this function never acquires
// any lock but its own); safe to call from a host test in place of a real
// safety_poll_task.
void heat_enable_service_pending_release(void);

// True if `who` currently holds a claim (whether or not it was granted).
bool heat_enable_is_held(heat_enable_claimant_t who);

// Independent expiry for a claim. The claimant arms it with its own worst-case run length plus a margin; if the
// claimant's task wedges or dies, safety_poll_task (heat_enable_service_limits) calls on_expire with no lock held,
// and the callback must drop the run's relays FIRST and release the claim second. The claimant disarms on its own
// normal teardown. Claimant-generic: any claimant (the guided CT cal today) can use it.
typedef void (*heat_enable_limit_expire_fn)(void);
void heat_enable_claim_limit_arm(heat_enable_claimant_t who, uint32_t now_ms, uint32_t limit_ms,
                                 heat_enable_limit_expire_fn on_expire);
void heat_enable_claim_limit_disarm(heat_enable_claimant_t who);
void heat_enable_service_limits(uint32_t now_ms);

// True while a commissioning/test claimant (the guided CT cal) holds a claim. Fed to the Pico's HEAT_OWNER_ACTIVE
// context flag so its tc-type heat-safety gate treats a test energize like any other heat owner.
bool heat_enable_test_claimant_held(void);

// True if a request is currently standing AND the safety link accepted it.
// This is what "we actually asked for K4" means; whether K4 then closed is
// SaftyFW's decision, read back from SAFETY_FLAG_RELAY in the cached status.
bool heat_enable_is_granted(void);

// True if someone holds a claim but the request has not been accepted --
// i.e. heat was asked for and the ask did not land. Surfaced so the UI/logs
// can say so rather than showing a run that looks normal and heats nothing.
bool heat_enable_retry_pending(void);

// Retries a claim whose request never landed (link down at start, link
// dropped and came back). Cheap and a no-op unless retry_pending is true, so
// it can be called from a slow periodic task -- profile_executor.c's
// watchdog task calls it every WATCHDOG_CHECK_PERIOD_MS. Deliberately does
// NOT re-assert an already-granted request: a granted request is sent once
// per run, not once per tick.
//
// CORRECTION 2026-09-15 (review of 8813bedd): this comment used to say the
// function "also drives a stuck release drain
// (heat_enable_service_pending_release()) ... this module's second,
// independent chance to send an owed release if safety_poll_task is wedged".
// That has not been true since 059a896e's HIGH-2 fix removed the drain call
// -- it put the full blocking UART release chain on profile_exec_wdt's
// stack, the exact task class 1c8d7f6e existed to keep it off. reconcile()
// retries a stuck ENABLE and nothing else; a stuck RELEASE has exactly one
// driver, safety_poll_task. See heat_enable_reconcile()'s body comment.
//
// NOT CHEAP IN THE WORST CASE, despite "cheap and a no-op" above: when it
// does have a retry to make it calls send_enable(), which can block for
// ~5.2 s on safety-link xact_lock contention. Callers on a periodic task
// must run it LAST in their loop body, never ahead of liveness checks --
// profile_executor.c's watchdog loop documents why at its call site.
void heat_enable_reconcile(void);

// F1 (safety link review 2026-10-09): REQUEST_ENABLE is fire-and-forget, so a
// Pico reboot, a GRACE-dropped request, a CRC-dropped frame or a transient Pico
// refusal loses the grant while granted==true. The watchdog feeds the Pico's
// reported state here each tick (before heat_enable_reconcile()): `fresh` =
// DIAG/STATUS recent, `diag_state` = SAFETY_LINK_DIAG_STATE_*, `k4_closed` =
// SAFETY_FLAG_RELAY. While a grant is held, the Pico is ARMED and K4 stays open
// for 3 s, the grant is marked not-granted so reconcile re-sends it, with
// 6/12/24/48 s backoff and at most 4 re-requests; after that
// heat_enable_grant_unconfirmed() reads true, is_granted() reads false and
// retry_pending() reads true until K4 closes or the claim is released.
void heat_enable_note_pico_state(bool fresh, uint8_t diag_state, bool k4_closed, uint32_t now_ms);
bool heat_enable_grant_unconfirmed(void);

// Safety-link fix batch 2, MED-1: Pico reboot cause. The watchdog feeds
// safety_link's pico_reboot_seq, whether a DIAG frame arrived since that
// reboot, and that DIAG's boot_reason (call BEFORE note_pico_state). A reboot
// with a claim held is classified from the new boot's DIAG: WATCHDOG, BROWNOUT,
// STACK_OVERFLOW, MALLOC_FAILED or ASSERT_FAILED -> heat_enable_reboot_hold()
// reads true, the standing/queued request is withdrawn and neither F1 nor
// reconcile will re-request (the caller pauses the firing with a reason).
// Anything else keeps the F1 behaviour (re-request once ARMED). Cleared when
// the last claim is released.
void heat_enable_note_pico_boot(uint32_t reboot_seq, bool diag_since_reboot, uint8_t boot_reason,
                                uint32_t now_ms);
bool heat_enable_reboot_hold(void);
// PF-01: tell heat_enable whether a frame carrying a Pico boot id has arrived since the ESP booted. While
// false, note_pico_boot takes no baseline and acquire is withheld (fail closed).
void heat_enable_note_boot_id_seen(bool seen);
// PF-04: feed every tick (before note_pico_boot): the Pico's current boot id (valid only while known) and whether
// the Pico booted before this ESP (DIAG uptime greater than ESP uptime). When the PR-01 first-sight verdict of an
// ESP boot sees the SAME boot id this ESP already acted on in an earlier boot (RTC-persisted, no NVS write), its
// boot-reason byte is stale news and does not latch a fatal reboot. A different or unknown boot id, or a Pico
// younger than the ESP, still latches (Pico watchdog reset while the ESP was down).
void heat_enable_note_pico_boot_identity(bool id_valid, uint8_t boot_id, bool pico_older_than_esp);
// PF-04: true when the current reboot hold is a fatal boot reason found at the ESP's first sight of the Pico (the
// Pico reset before this ESP boot), not a live reboot; the executor pauses with "pico_fatal_before_esp_boot".
bool heat_enable_reboot_hold_first_sight(void);
#ifdef KILNCTL_HEAT_ENABLE_TEST_HOOK
// Host tests only: forget the RTC-persisted acted-on Pico boot id (simulates a power-on of the ESP).
void heat_enable_forget_acted_boot_id_for_host_tests(void);
#endif
// PF-03: true when the current reboot hold came from a claimless lost-trip latch, not a fatal reboot.
bool heat_enable_reboot_hold_lost_trip_only(void);
// BT-02: true when the current reboot hold is a second benign Pico reboot inside the repeat window (not fatal).
bool heat_enable_reboot_hold_repeated_benign(void);
// PR-04: true while a claim is held but no Pico boot id has arrived (heat withheld, fail closed); the executor
// pauses with reason "pico_boot_id_unseen" so the run shows why.
bool heat_enable_boot_id_unseen_blocked(void);

// Host tests only: mark the boot id as seen and its first sight consumed. Production never calls this
// (heat_enable_init starts with the boot id unseen, PR-03).
#ifdef KILNCTL_HEAT_ENABLE_TEST_HOOK
void heat_enable_assume_boot_id_seen_for_host_tests(void);
#endif
// PR-02: the DIAG's trip reason/mask (call before note_pico_state, only meaningful for the current boot's DIAG).
// A claimless lost-trip latch expires only when the trips cleared on the new boot cover the lost trip's reason.
void heat_enable_note_pico_trip_info(uint8_t trip_reason, uint16_t trip_mask);
// PF-03: observability for /api/status (any pointer may be NULL).
void heat_enable_get_reboot_state(uint32_t *seq, bool *fatal_latched, bool *lost_trip_only);
// True while a Pico reboot with a claim held is still unclassified (no DIAG of
// the new boot yet): heat is withheld, the cause is unknown. The profile
// executor shows it as pause_reason "pico_reboot_undecided" while RUNNING.
bool heat_enable_reboot_undecided(void);

// Diagnostics/host-test counters: how many REQUEST_ENABLE(true) frames were
// accepted by the link, and how many REQUEST_ENABLE(false) frames were sent.
// A run that starts and stops once, on a healthy link, moves each by exactly
// one.
uint32_t heat_enable_enable_send_count(void);
uint32_t heat_enable_release_send_count(void);

#ifdef __cplusplus
}
#endif

#endif // KILNCTL_HEAT_ENABLE_H
