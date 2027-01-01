// Host tests for App/drivers/safety/readiness_gate.h -- the firing interlock
// the owner asked for on 2026-09-09, closing the gap that /api/readiness
// gated NOTHING (readiness_http.h's own top comment, before this pass:
// "an operator can start a firing with any item on this page showing red").
//
// WHAT THIS FILE MUST PROVE, and why each part is here:
//
//  1. Each blocking item INDEPENDENTLY refuses a start. A gate that refuses
//     on any one condition would pass a test that only ever sets all four at
//     once, so every "blocks" test below sets exactly ONE fact bad and leaves
//     the other five in their ready state.
//
//  2. A fully-ready board is ALLOWED. This is the half that a badly-written
//     test skips: a gate hardwired to `return true` passes every refusal test
//     in this file and would brick the kiln. test_fully_ready_board_is_allowed()
//     and the cross-product's "no NOT_DONE item => no block" arm are what
//     stand between that mistake and the bench.
//
//  3. THE BICONDITIONAL the whole design rests on (readiness_gate.h's top
//     comment): the gate blocks item X if and only if item X's DISPLAYED
//     status -- the one readiness_http.c renders into /api/readiness -- is
//     READY_NOT_DONE. test_gate_and_display_agree_over_the_cross_product()
//     walks all 256 fact combinations and checks both directions, plus that
//     the item NAMED is the first NOT_DONE one in gate order. This is the
//     honest form of "a check that fails if the gate and the display can
//     disagree" for the DECISION side; check_readiness_gate_display_agreement.ps1
//     covers the wiring side (that readiness_http.c still feeds these same
//     predicates into these same item keys).
//
// FAKES: readiness_gate.h declares readiness_gate_collect() and defines
// everything else as static inline, exactly so this file can supply that one
// body and reach the real decision.
//
// Own, separate executable (own main()): this file defines a body for
// readiness_gate_collect(), which readiness_gate.c also defines -- linking
// both into one binary would be a duplicate symbol.
//
// NEGATIVE TEST (performed 2026-09-09, RED confirmed, restored by hand):
// changing readiness_gate.h's estop branch from
//     readiness_estop_verification_status(f->estop_verified) == READY_NOT_DONE
// to
//     false
// (i.e. the pre-2026-09-09 behaviour, where estop_verified was advisory only)
// fails this file with:
//   FAIL test_readiness_gate.c:<N>: an unverified E-stop interlock refuses the start
//   FAIL test_readiness_gate.c:<N>: gate blocks <=> some displayed item is NOT_DONE
// Restore by reversing the edit textually; `git diff` on readiness_gate.h
// then comes back empty. Do NOT use git stash/checkout/restore to undo it --
// this tree is shared with other sessions.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "../drivers/safety/readiness_gate.h"

/* The fake board. readiness_gate_collect() below hands this struct straight
 * back, so readiness_gate_refuses_start() -- the wrapper the real start paths
 * call -- runs its real body over facts this file controls. */
static readiness_gate_facts_t s_fake_facts;

void readiness_gate_collect(readiness_gate_facts_t *out)
{
    if (out != NULL) {
        *out = s_fake_facts;
    }
}

/* The state of a board with nothing wrong with it: not in recovery mode, a
 * live safety link with no trip latched, no stored crash record, and an
 * E-stop interlock a human has verified. Every "one thing is wrong" test
 * below starts from exactly this and changes ONE field. */
static void set_fully_ready(void)
{
    memset(&s_fake_facts, 0, sizeof(s_fake_facts));
    s_fake_facts.recovery_mode = false;
    s_fake_facts.safety_link_up = true;
    s_fake_facts.safety_trip_mask = 0u;
    s_fake_facts.crash_have_record = false;
    s_fake_facts.crash_acknowledged = false;
    s_fake_facts.estop_verified = true;
    /* 2026-09-14: the ceiling-match item, promoted into this gate the same
     * way estop_verified was. Not diverged -- the two sides agree. */
    s_fake_facts.ceiling_diverged = false;
    /* docs/PICO_AUTO_UPDATE.md's new item: not blocked, i.e. the
     * Pico's firmware version matches (or the boot-time glue has not
     * flagged an unrecoverable mismatch). */
    s_fake_facts.pico_update_blocked = false;
    /* docs/CT_ATTRIBUTION_VERIFICATION.md's new item. PASS is the only
     * fact that reads READY_OK; on the actual bench fixture the reachable
     * value is INCONCLUSIVE, which deliberately does NOT block a start --
     * test_ct_attribution_non_fail_verdicts_do_not_block() below is the half
     * of the owner's rule that a FAIL-only test would miss. */
    s_fake_facts.ct_attribution = READINESS_CT_ATTR_PASS;
    /* Guard 9's watchdog task started this boot. */
    s_fake_facts.guard9_startup_failed = false;
    /* No H9 CT alarm standing. */
    s_fake_facts.ct_leak_alarm_active = false;
}

/* ---- 2. the allowed case ------------------------------------------------- */

static void test_fully_ready_board_is_allowed(void)
{
    TEST_SECTION("a fully-ready board is ALLOWED to start (the half a refuse-everything gate fails)");
    set_fully_ready();
    char msg[192];
    strcpy(msg, "untouched");
    readiness_gate_block_t which = READINESS_GATE_BLOCK_ESTOP_VERIFIED;
    bool refused = readiness_gate_refuses_start(msg, sizeof(msg), &which);
    TEST_CHECK(!refused, "a fully-ready board is not refused");
    TEST_CHECK(which == READINESS_GATE_OK, "out_which reads READINESS_GATE_OK when nothing blocks");
    TEST_CHECK(strcmp(msg, "untouched") == 0,
               "the refusal message is left untouched when nothing blocks");
}

/* ---- 1. each item, independently ----------------------------------------- */

/* Every refusal must NAME its item, or the operator gets a board that says no
 * and nothing else -- the "reads as a broken board" failure this task exists
 * to avoid. `needle` is checked case-insensitively-ish by exact substring on
 * the distinctive uppercase word each message front-loads. */
static void check_one_blocking_item(const char *what, readiness_gate_block_t expect, const char *needle)
{
    char msg[192];
    memset(msg, 0, sizeof(msg));
    readiness_gate_block_t which = READINESS_GATE_OK;
    bool refused = readiness_gate_refuses_start(msg, sizeof(msg), &which);
    TEST_CHECK(refused, what);
    TEST_CHECK(which == expect, "the refusal names the correct item");
    TEST_CHECK(msg[0] != '\0', "the refusal writes an operator-facing message");
    TEST_CHECK(strstr(msg, needle) != NULL, "the message says WHICH condition blocked the start");
    TEST_CHECK(strstr(msg, needle) - msg < 80,
               "the item is front-loaded, so a truncating LCD dialog still shows it");
}

static void test_recovery_mode_alone_refuses(void)
{
    TEST_SECTION("recovery mode alone refuses a start");
    set_fully_ready();
    s_fake_facts.recovery_mode = true;
    check_one_blocking_item("a recovery-mode boot refuses the start", READINESS_GATE_BLOCK_RECOVERY_MODE,
                            "RECOVERY MODE");
}

static void test_safety_trip_alone_refuses(void)
{
    TEST_SECTION("a latched safety trip alone refuses a start");
    set_fully_ready();
    s_fake_facts.safety_trip_mask = 0x0020u; /* SAFETY_TRIP_MAIN_FAULT, S6a (trip_mask = 1 << (reason-1) = 1 << 5) -- what a reboot latches */
    check_one_blocking_item("a latched safety trip refuses the start", READINESS_GATE_BLOCK_SAFETY_TRIP,
                            "safety processor tripped");
}

static void test_crash_report_alone_refuses(void)
{
    TEST_SECTION("an unacknowledged crash report alone refuses a start");
    set_fully_ready();
    s_fake_facts.crash_have_record = true;
    s_fake_facts.crash_acknowledged = false;
    check_one_blocking_item("an unacknowledged crash report refuses the start",
                            READINESS_GATE_BLOCK_CRASH_REPORT, "UNACKNOWLEDGED CRASH REPORT");
}

static void test_estop_unverified_alone_refuses(void)
{
    TEST_SECTION("an unverified E-stop interlock alone refuses a start (the NEW enforcement)");
    set_fully_ready();
    s_fake_facts.estop_verified = false;
    check_one_blocking_item("an unverified E-stop interlock refuses the start",
                            READINESS_GATE_BLOCK_ESTOP_VERIFIED, "emergency stop has not been tested");
}

static void test_ceiling_divergence_alone_refuses(void)
{
    /* 2026-09-14 owner decision, verbatim: "if a config doesn't land and
     * match on both sides then alarm and dissable heaters" -- this gate's
     * own item is the display/start-blocking half of that; the ACTIVE
     * heaters-off half lives in safety_ceiling_sync.c's enforcement, driven
     * by the exact same safety_ceiling_sync_is_diverged() verdict this
     * fact is a stand-in for (config_divergence.h's format-version+hash
     * identity check covers a numeric mismatch, an unconfirmed/"unarmed"
     * Pico, and a hash/version mismatch all under this one boolean --
     * config_divergence.h's own host tests cover those cases at the
     * comparator level; this gate only needs to prove it reacts to the
     * boolean correctly). */
    TEST_SECTION("a safety config divergence alone refuses a start (the NEW 2026-09-14 enforcement)");
    set_fully_ready();
    s_fake_facts.ceiling_diverged = true;
    check_one_blocking_item("a ceiling divergence refuses the start", READINESS_GATE_BLOCK_CEILING_MISMATCH,
                            "ceiling");
}

static void test_pico_update_blocked_alone_refuses(void)
{
    /* docs/PICO_AUTO_UPDATE.md owner decision, verbatim: "on an
     * unrecoverable version mismatch the ESP refuses to fire until
     * matched" -- an actual block, not a warning surface. This gate's item
     * is the enforcement half of that; pico_auto_update_state_is_blocking()
     * (currently a stub returning false until the boot-time glue lands) is
     * the same live verdict readiness_http.c's "pico_update" item shows. */
    TEST_SECTION("an unrecoverable Pico version mismatch alone refuses a start (the NEW enforcement)");
    set_fully_ready();
    s_fake_facts.pico_update_blocked = true;
    check_one_blocking_item("a blocked Pico auto-update refuses the start", READINESS_GATE_BLOCK_PICO_UPDATE,
                            "VERSION");
}

static void test_ct_attribution_fail_alone_refuses(void)
{
    /* docs/CT_ATTRIBUTION_VERIFICATION.md, owner decision: "a FAIL
     * blocks both the step and firing". A FAIL means a current clamp is not
     * on the conductor the configuration names, so the over-current guard is
     * aimed at the wrong zone -- it reads as armed and healthy while
     * protecting nothing. */
    TEST_SECTION("a FAILED CT attribution alone refuses a start (the NEW enforcement)");
    set_fully_ready();
    s_fake_facts.ct_attribution = READINESS_CT_ATTR_FAIL;
    check_one_blocking_item("a failed CT attribution refuses the start",
                            READINESS_GATE_BLOCK_CT_ATTRIBUTION, "CT ATTRIBUTION");
}

static void test_guard9_startup_failure_alone_refuses(void)
{
    /* Owner decision 2026-10-04 (M13 third-sweep follow-up): a guard-9
     * startup failure blocks a firing, and the refusal says what was detected
     * (guard 9 did not start) and what to do (reboot; reflash if it repeats). */
    TEST_SECTION("a guard-9 startup failure alone refuses a start (owner decision 2026-10-04)");
    set_fully_ready();
    s_fake_facts.guard9_startup_failed = true;
    check_one_blocking_item("a guard-9 startup failure refuses the start", READINESS_GATE_BLOCK_STARTUP_GUARD9,
                            "GUARD 9");
    char msg[192];
    readiness_gate_refuses_start(msg, sizeof(msg), NULL);
    TEST_CHECK(strstr(msg, "did not start") != NULL, "the message says what was detected");
    TEST_CHECK(strstr(msg, "Reboot") != NULL, "the message says what to do");
    TEST_CHECK(readiness_startup_guard9_status(true) == READY_NOT_DONE, "the displayed item reads NOT_DONE");
    TEST_CHECK(readiness_startup_guard9_status(false) == READY_OK, "and OK when guard 9 started");
}

static void test_ct_leak_alarm_alone_refuses(void)
{
    /* Owner decision 2026-10-04 (H9 CT alarm): CT current with every relay
     * off refuses a NEW firing. It cannot cut power; it must not let a firing
     * start on top of a conducting fault. */
    TEST_SECTION("an active H9 CT alarm alone refuses a start (owner decision 2026-10-04)");
    set_fully_ready();
    s_fake_facts.ct_leak_alarm_active = true;
    check_one_blocking_item("an active CT alarm refuses the start", READINESS_GATE_BLOCK_CT_LEAK_ALARM, "CT ALARM");
    TEST_CHECK(readiness_ct_leak_alarm_status(true) == READY_NOT_DONE, "the displayed item reads NOT_DONE");
    TEST_CHECK(readiness_ct_leak_alarm_status(false) == READY_OK, "and OK when clear");
}

/* ---- the cases that must NOT block --------------------------------------- */

/* THE OTHER HALF of the owner's rule, and the half a careless implementation
 * gets wrong: an INCONCLUSIVE verdict blocks only the wizard step, never the
 * firing interlock. On the ~4 W bench fixture every zone draws about 23 mA
 * against a 45 mA sweep floor, so INCONCLUSIVE is the ONLY outcome this
 * hardware can produce -- a gate that blocked on it could never fire at all.
 * NEVER_RUN and STALE ride the same rule: neither is evidence of miswiring,
 * and a board that has simply never run the step must not be bricked by it. */
static void test_ct_attribution_non_fail_verdicts_do_not_block(void)
{
    TEST_SECTION("INCONCLUSIVE / STALE / never-run CT attribution never blocks firing");
    readiness_ct_attribution_fact_t non_blocking[] = {
        READINESS_CT_ATTR_NOT_INSTALLED,
        READINESS_CT_ATTR_NEVER_RUN,
        READINESS_CT_ATTR_STALE,
        READINESS_CT_ATTR_INCONCLUSIVE,
        READINESS_CT_ATTR_PASS,
    };
    for (size_t i = 0; i < sizeof(non_blocking) / sizeof(non_blocking[0]); i++) {
        set_fully_ready();
        s_fake_facts.ct_attribution = non_blocking[i];
        char msg[192];
        strcpy(msg, "untouched");
        TEST_CHECK(!readiness_gate_refuses_start(msg, sizeof(msg), NULL),
                   "a CT attribution verdict short of FAIL does not refuse a start");
        TEST_CHECK(strcmp(msg, "untouched") == 0, "no message written when nothing blocks");
    }
    /* And the asymmetry is real, not an accident of all five reading OK: the
     * three "cannot yet" values must still be visibly NOT ready on the page,
     * which is what blocks the wizard step. */
    TEST_CHECK(readiness_ct_attribution_status(READINESS_CT_ATTR_INCONCLUSIVE) == READY_CANNOT_YET,
               "INCONCLUSIVE displays as CANNOT_YET -- blocks the wizard step, not the firing");
    TEST_CHECK(readiness_ct_attribution_status(READINESS_CT_ATTR_STALE) == READY_CANNOT_YET,
               "a STALE verdict displays as CANNOT_YET, never as the verdict it once was");
    TEST_CHECK(readiness_ct_attribution_status(READINESS_CT_ATTR_NEVER_RUN) == READY_CANNOT_YET,
               "a never-run check displays as CANNOT_YET");
    TEST_CHECK(readiness_ct_attribution_status(READINESS_CT_ATTR_FAIL) == READY_NOT_DONE,
               "and only FAIL reads NOT_DONE, which is what this gate blocks on");
}


static void test_acknowledged_crash_does_not_block(void)
{
    TEST_SECTION("an ACKNOWLEDGED crash report does not block -- the operator has an action and took it");
    set_fully_ready();
    s_fake_facts.crash_have_record = true;
    s_fake_facts.crash_acknowledged = true;
    char msg[192];
    strcpy(msg, "untouched");
    TEST_CHECK(!readiness_gate_refuses_start(msg, sizeof(msg), NULL),
               "a reviewed and acknowledged crash record does not refuse a start");
    TEST_CHECK(strcmp(msg, "untouched") == 0, "no message written when nothing blocks");
}

static void test_link_down_is_not_this_gates_refusal(void)
{
    /* readiness_safety_trip_status() maps a down link to CANNOT_YET, not
     * NOT_DONE, deliberately: with the link down the ESP cannot tell "not
     * tripped" from "do not know", and profile_executor_run()'s
     * relay_authority_on_blocked() check already refuses a down-link start in
     * far better words ("heat is blocked ... usually the safety link down").
     * If this gate ALSO blocked here it would report the wrong item for the
     * most common bench failure. This test pins that choice so a future
     * "tighten the gate" edit has to argue with it explicitly. */
    TEST_SECTION("a DOWN safety link is CANNOT_YET, not this gate's refusal (relay_authority owns it)");
    set_fully_ready();
    s_fake_facts.safety_link_up = false;
    s_fake_facts.safety_trip_mask = 0x0040u; /* unknowable while the link is down */
    TEST_CHECK(readiness_safety_trip_status(false, 0x0040u) == READY_CANNOT_YET,
               "precondition: the shared predicate calls a down link CANNOT_YET");
    TEST_CHECK(!readiness_gate_refuses_start(NULL, 0, NULL),
               "a down safety link is not refused BY THIS GATE (relay_authority_on_blocked() is)");
}

static void test_item_class_trip_is_runtime_and_gate_still_refuses(void)
{
    /* Owner 2026-12-18: class is presentation only. safety_trip is runtime
     * state (not a setup item) yet the firing gate must still refuse on it. */
    TEST_SECTION("readiness_item_class: trip is runtime, setup items are setup, gate still refuses a trip");
    TEST_CHECK(strcmp(readiness_item_class("safety_trip"), "runtime") == 0, "safety_trip is runtime");
    TEST_CHECK(strcmp(readiness_item_class("network"), "setup") == 0, "network is setup");
    {
        static const char *const rt[] = {"safety_trip", "hardware", "safety_context", "ct_leak_alarm", "startup",
                                         "startup_guard9", "crash_report", "recovery_mode", "cfg_fs",
                                         "pico_update", "zone_aux_conversion", "safety_link_never_up"};
        bool all_rt = true;
        for (size_t i = 0; i < sizeof(rt) / sizeof(rt[0]); i++) {
            all_rt = all_rt && strcmp(readiness_item_class(rt[i]), "runtime") == 0;
        }
        TEST_CHECK(all_rt, "all 12 runtime keys classify as runtime");
        TEST_CHECK(strcmp(readiness_item_class_json("network"), "") == 0 &&
                   strcmp(readiness_item_class_json("cfg_fs"), ",\"class\":\"runtime\"") == 0,
                   "class JSON emitted only for runtime items");
    }
    TEST_CHECK(strcmp(readiness_item_class("estop_verified"), "setup") == 0 && strcmp(readiness_item_class("calibration"), "setup") == 0 &&
               strcmp(readiness_item_class("safety_ceiling_match"), "setup") == 0, "estop_verified, calibration, safety_ceiling_match are setup");
    TEST_CHECK(strcmp(readiness_item_class("brand_new_item"), "setup") == 0, "unknown key fails closed to setup");
    set_fully_ready();
    s_fake_facts.safety_link_up = true;
    s_fake_facts.safety_trip_mask = 0x0080u;
    TEST_CHECK(readiness_gate_refuses_start(NULL, 0, NULL), "an active trip still refuses a start (class changes nothing)");
}

static void test_trip_message_names_the_latched_reasons(void)
{
    /* Owner/coordinator 2026-12-18: an S7 E-stop latch must be named S7, not
     * blamed on S6a; several bits are all listed. Refusal logic unchanged. */
    char msg[256];
    TEST_SECTION("refusal text decodes trip_mask (0x0080 -> S7, multi-bit lists all)");
    set_fully_ready();
    s_fake_facts.safety_link_up = true;
    s_fake_facts.safety_trip_mask = 0x0080u;
    msg[0] = '\0';
    TEST_CHECK(readiness_gate_refuses_start(msg, sizeof(msg), NULL), "0x0080 refuses");
    TEST_CHECK(strstr(msg, "S7") != NULL && strstr(msg, "Release the E-stop") != NULL && strstr(msg, "admin login needed") != NULL, "0x0080 text names S7 + remedy");
    TEST_CHECK(strstr(msg, "S6a") == NULL, "0x0080 text does not blame S6a");
    s_fake_facts.safety_trip_mask = 0x00A0u; /* S6a + S7 */
    msg[0] = '\0';
    TEST_CHECK(readiness_gate_refuses_start(msg, sizeof(msg), NULL), "0x00A0 refuses");
    TEST_CHECK(strstr(msg, "S6a main ctrl fault, S7 E-stop") != NULL, "multi-bit text lists S6a and S7, comma-joined");
    TEST_CHECK(strchr(msg, '"') == NULL && strchr(msg, '\\') == NULL, "trip text is JSON-safe");
    /* histlead: every trip reason reads plainly: its existing short name, and a remedy that is right for it. */
    {
        bool ok = true;
        for (unsigned b = 0; b < 16; b++) {
            if (b == 10u) continue; /* bit 10 (S10) has no trip code: the name table says "unknown guard" */
            char m[READINESS_GATE_MSG_CAP];
            set_fully_ready();
            s_fake_facts.safety_link_up = true;
            s_fake_facts.safety_trip_mask = (uint16_t)(1u << b);
            readiness_gate_evaluate(&s_fake_facts, m, sizeof(m));
            bool named = strstr(m, safety_trip_words_short((uint8_t)(b + 1u))) != NULL;
            bool starts = strncmp(m, "refused -- the safety processor tripped (", 41) == 0;
            bool clearable = (b != 9u && b != 14u && b != 15u);
            bool says_clear = strstr(m, "(admin login needed)") != NULL;
            char bigm[1024]; readiness_gate_evaluate(&s_fake_facts, bigm, sizeof(bigm));
            bool fits_lcd = strcmp(m, bigm) == 0; /* untruncated; the LCD modal is UI_CONFIRM_WIDTH_PX (400 px) wide and wraps it */
            ok = ok && named && starts && (clearable == says_clear) && fits_lcd;
            if (!(named && starts && (clearable == says_clear) && fits_lcd)) printf("  bit %u: %s\n", b, m);
        }
        TEST_CHECK(ok, "every trip bit: plain text, its name, Clear Trip + admin login only where clearing helps, untruncated in READINESS_GATE_MSG_CAP");
    }
    /* Every single bit and all bits, at the smallest real caller cap too. */
    {
        bool ok = true;
        static const size_t caps[] = {256, 96, 40};
        for (size_t c = 0; c < 3; c++) {
            for (unsigned b = 0; b <= 16; b++) {
                set_fully_ready();
                s_fake_facts.safety_link_up = true;
                s_fake_facts.safety_trip_mask = (b == 16) ? 0xFFFFu : (uint16_t)(1u << b);
                memset(msg, 'X', sizeof(msg));
                readiness_gate_block_t w = readiness_gate_evaluate(&s_fake_facts, msg, caps[c]);
                ok = ok && w == READINESS_GATE_BLOCK_SAFETY_TRIP && memchr(msg, '\0', caps[c]) != NULL &&
                     strchr(msg, '"') == NULL && strchr(msg, '\\') == NULL;
            }
        }
        TEST_CHECK(ok, "all 16 single bits + 0xFFFF: refused, NUL-terminated within cap, JSON-safe");
    }
    /* Every single bit is untruncated at the 192-byte gate cap and in the 192-byte readiness detail. */
    {
        bool gate_ok = true, detail_ok = true;
        for (unsigned b = 0; b < 16; b++) {
            char big[1024], small[READINESS_GATE_MSG_CAP], d_big[1024], d_small[192];
            set_fully_ready();
            s_fake_facts.safety_link_up = true;
            s_fake_facts.safety_trip_mask = (uint16_t)(1u << b);
            readiness_gate_evaluate(&s_fake_facts, big, sizeof(big));
            readiness_gate_evaluate(&s_fake_facts, small, sizeof(small));
            gate_ok = gate_ok && strcmp(big, small) == 0;
            /* readiness_http.c's safety_trip detail: prefix, then the words decoded straight after it. */
            int nb = snprintf(d_big, sizeof(d_big), "safety trip latched (diag_trip_mask 0x%04X): ", (unsigned)(1u << b));
            safety_trip_mask_words((uint16_t)(1u << b), d_big + nb, sizeof(d_big) - (size_t)nb);
            int ns = snprintf(d_small, sizeof(d_small), "safety trip latched (diag_trip_mask 0x%04X): ", (unsigned)(1u << b));
            safety_trip_mask_words((uint16_t)(1u << b), d_small + ns, sizeof(d_small) - (size_t)ns);
            detail_ok = detail_ok && strcmp(d_big, d_small) == 0;
        }
        TEST_CHECK(gate_ok, "each single trip bit is untruncated at READINESS_GATE_MSG_CAP");
        TEST_CHECK(detail_ok, "each single trip bit is untruncated in the 192-byte readiness detail");
    }
    /* S9 first: a full mask can never cut the S9 name and remedy off. */
    {
        char small[96];
        safety_trip_mask_words(0xFFFFu, small, sizeof(small));
        TEST_CHECK(strstr(small, "NOT clearable") != NULL && strstr(small, safety_trip_words_short(10u)) != NULL,
                   "0xFFFF in a small buffer still carries the S9 name and its remedy");
    }
    /* Remedy precedence (M2). */
    set_fully_ready();
    s_fake_facts.safety_link_up = true;
    s_fake_facts.safety_trip_mask = 0x0200u | 0x0080u;
    readiness_gate_evaluate(&s_fake_facts, msg, sizeof(msg));
    TEST_CHECK(strstr(msg, "NOT clearable") != NULL && strstr(msg, "Release the E-stop") == NULL, "S9 outranks E-stop remedy");
    s_fake_facts.safety_trip_mask = 0x4000u | 0x0080u;
    readiness_gate_evaluate(&s_fake_facts, msg, sizeof(msg));
    TEST_CHECK(strstr(msg, "Power-cycle the safety processor") != NULL, "config-corrupt remedy outranks E-stop");
    s_fake_facts.safety_trip_mask = 0x8000u;
    readiness_gate_evaluate(&s_fake_facts, msg, sizeof(msg));
    TEST_CHECK(strstr(msg, "Power-cycle the safety processor") != NULL, "self-test fail remedy is power-cycle");
    s_fake_facts.safety_trip_mask = 0x0020u;
    readiness_gate_evaluate(&s_fake_facts, msg, sizeof(msg));
    TEST_CHECK(strstr(msg, "The main controller signalled a fault (a reboot can cause it)") != NULL &&
               strstr(msg, "latches") == NULL, "S6a text: no blind-clear claim that a reboot latched it");
    /* LOW-2: S9 first with its remedy even in a multi-bit mask and a small buffer */
    {
        static const uint16_t masks[] = {0x0207u, 0x02A5u /* 5 bits incl. S9 */, 0x8283u};
        bool ok = true;
        for (size_t k = 0; k < sizeof(masks) / sizeof(masks[0]); k++) {
            char sm[96];
            (void)safety_trip_refusal_words(masks[k], sm, sizeof(sm));
            ok = ok && strstr(sm, "S9 contactor welded") != NULL && strstr(sm, "NOT clearable here") != NULL && memchr(sm, '\0', sizeof(sm)) != NULL;
        }
        TEST_CHECK(ok, "multi-bit masks: S9 name and NOT clearable remedy first, they survive a 96 B buffer");
        char tm[READINESS_GATE_MSG_CAP];
        (void)safety_trip_refusal_words(0x0008u, tm, sizeof(tm));
        TEST_CHECK(strstr(tm, "when the test is done (admin login needed)") != NULL && strstr(tm, "Fix the cause") == NULL,
                   "TEST trip (reason 4): clear it when the test is done, no fix-the-cause");
    }
}

static void test_null_facts_are_not_a_green_light(void)
{
    TEST_SECTION("NULL facts refuse -- a caller that cannot produce facts must not be able to fire");
    char msg[192];
    memset(msg, 0, sizeof(msg));
    readiness_gate_block_t which = READINESS_GATE_OK;
    which = readiness_gate_evaluate(NULL, msg, sizeof(msg));
    TEST_CHECK(which != READINESS_GATE_OK, "readiness_gate_evaluate(NULL, ...) blocks");
    TEST_CHECK(msg[0] != '\0', "and still says something to the operator");
}

static void test_no_message_buffer_does_not_change_the_decision(void)
{
    TEST_SECTION("passing NULL/0 for the message buffer changes nothing but the message");
    set_fully_ready();
    s_fake_facts.estop_verified = false;
    TEST_CHECK(readiness_gate_refuses_start(NULL, 0, NULL),
               "still refused with no message buffer");
    set_fully_ready();
    TEST_CHECK(!readiness_gate_refuses_start(NULL, 0, NULL),
               "still allowed with no message buffer");
}

/* ---- 3. the biconditional ------------------------------------------------ */

/* The DISPLAY side, computed exactly the way readiness_http.c's handler
 * computes it for these four items: same predicates, same arguments. If the
 * gate can ever disagree with this, the operator sees a green checklist over
 * a board that refuses to fire, or a red one over a board that fires. */
static readiness_gate_block_t first_not_done_item(const readiness_gate_facts_t *f)
{
    if (readiness_recovery_mode_status(f->recovery_mode) == READY_NOT_DONE) {
        return READINESS_GATE_BLOCK_RECOVERY_MODE;
    }
    if (readiness_safety_trip_status(f->safety_link_up, f->safety_trip_mask) == READY_NOT_DONE) {
        return READINESS_GATE_BLOCK_SAFETY_TRIP;
    }
    if (readiness_crash_report_status(f->crash_have_record, f->crash_acknowledged) == READY_NOT_DONE) {
        return READINESS_GATE_BLOCK_CRASH_REPORT;
    }
    if (readiness_estop_verification_status(f->estop_verified) == READY_NOT_DONE) {
        return READINESS_GATE_BLOCK_ESTOP_VERIFIED;
    }
    if (readiness_ceiling_match_status(f->safety_link_up, f->ceiling_diverged) == READY_NOT_DONE) {
        return READINESS_GATE_BLOCK_CEILING_MISMATCH;
    }
    if (readiness_pico_update_status(f->pico_update_blocked) == READY_NOT_DONE) {
        return READINESS_GATE_BLOCK_PICO_UPDATE;
    }
    if (readiness_ct_attribution_status(f->ct_attribution) == READY_NOT_DONE) {
        return READINESS_GATE_BLOCK_CT_ATTRIBUTION;
    }
    if (readiness_startup_guard9_status(f->guard9_startup_failed) == READY_NOT_DONE) {
        return READINESS_GATE_BLOCK_STARTUP_GUARD9;
    }
    if (readiness_ct_leak_alarm_status(f->ct_leak_alarm_active) == READY_NOT_DONE) {
        return READINESS_GATE_BLOCK_CT_LEAK_ALARM;
    }
    return READINESS_GATE_OK;
}

static void test_gate_and_display_agree_over_the_cross_product(void)
{
    /* 256 boolean combinations x the 6 values of the CT attribution fact,
     * which is an enum, not a bool -- a cross product that only walked its
     * false/true would never exercise STALE or INCONCLUSIVE, the two values
     * the owner's asymmetry actually turns on. */
    TEST_SECTION("gate blocks item X <=> item X's DISPLAYED status is NOT_DONE (all 6144 combinations)");
    int mismatches = 0;
    int blocked = 0;
    int allowed = 0;
    for (unsigned bits = 0; bits < 1024u; bits++) {
        readiness_gate_facts_t f;
        memset(&f, 0, sizeof(f));
        f.recovery_mode = (bits & 1u) != 0u;
        f.safety_link_up = (bits & 2u) != 0u;
        f.safety_trip_mask = (bits & 4u) ? 0x0040u : 0u;
        f.crash_have_record = (bits & 8u) != 0u;
        f.crash_acknowledged = (bits & 16u) != 0u;
        f.estop_verified = (bits & 32u) != 0u;
        f.ceiling_diverged = (bits & 64u) != 0u;
        f.pico_update_blocked = (bits & 128u) != 0u;
        f.guard9_startup_failed = (bits & 256u) != 0u;
        f.ct_leak_alarm_active = (bits & 512u) != 0u;

        for (unsigned ct = 0; ct <= (unsigned)READINESS_CT_ATTR_FAIL; ct++) {
            f.ct_attribution = (readiness_ct_attribution_fact_t)ct;

            readiness_gate_block_t expect = first_not_done_item(&f);
            readiness_gate_block_t got = readiness_gate_evaluate(&f, NULL, 0);
            if (got != expect) {
                mismatches++;
            }
            if (expect == READINESS_GATE_OK) {
                allowed++;
            } else {
                blocked++;
            }
        }
    }
    TEST_CHECK(blocked + allowed == 1024 * 6,
               "every combination was walked, CT attribution's six values included");
    TEST_CHECK(mismatches == 0, "gate blocks <=> some displayed item is NOT_DONE, and names the same item");
    /* Both arms must actually be exercised, or "0 mismatches" is vacuous --
     * this is the same lesson as the vacuous-check history in CLAUDE.md. */
    TEST_CHECK(blocked > 0, "the cross product contains blocking combinations (not a vacuous pass)");
    TEST_CHECK(allowed > 0, "the cross product contains allowed combinations (not a refuse-everything gate)");
}

/* The four keys the gate names must be the four keys /api/readiness renders.
 * The .ps1 check does the real grep of readiness_http.c; this pins the string
 * constants themselves so a rename has to change both files or fail here. */
static void test_gate_keys_match_the_api_item_keys(void)
{
    TEST_SECTION("the gate's item keys are the /api/readiness item keys");
    TEST_CHECK(strcmp(READINESS_GATE_KEY_RECOVERY_MODE, "recovery_mode") == 0, "recovery_mode key");
    TEST_CHECK(strcmp(READINESS_GATE_KEY_SAFETY_TRIP, "safety_trip") == 0, "safety_trip key");
    TEST_CHECK(strcmp(READINESS_GATE_KEY_CRASH_REPORT, "crash_report") == 0, "crash_report key");
    TEST_CHECK(strcmp(READINESS_GATE_KEY_ESTOP, "estop_verified") == 0, "estop_verified key");
    TEST_CHECK(strcmp(READINESS_GATE_KEY_CEILING_MATCH, "safety_ceiling_match") == 0, "safety_ceiling_match key");
    TEST_CHECK(strcmp(READINESS_GATE_KEY_PICO_UPDATE, "pico_update") == 0, "pico_update key");
    TEST_CHECK(strcmp(READINESS_GATE_KEY_CT_ATTRIBUTION, "ct_attribution") == 0, "ct_attribution key");
    TEST_CHECK(strcmp(READINESS_GATE_KEY_STARTUP_GUARD9, "startup_guard9") == 0, "startup_guard9 key");
    TEST_CHECK(strcmp(READINESS_GATE_KEY_CT_LEAK_ALARM, "ct_leak_alarm") == 0, "ct_leak_alarm key");
}


/* ---- WIZ-A1: blocks_start, counted items, the emergency stop text ---------- */

static void test_blocks_start_follows_the_gate_and_the_executor_refusals(void)
{
    TEST_SECTION("WIZ-A1 blocks_start: true only for a NOT_DONE item a start really refuses, from the gate's own keys");
    /* Every gate block value: its key blocks at NOT_DONE and at nothing else. Walks the enum the gate walks, so a new block
     * value without a key (or a key the function does not know) fails here. */
    for (int b = (int)READINESS_GATE_BLOCK_RECOVERY_MODE; b <= (int)READINESS_GATE_BLOCK_LAST; b++) {
        const char *k = readiness_gate_item_key((readiness_gate_block_t)b);
        TEST_CHECK(k != NULL, "every gate block value has an item key");
        TEST_CHECK(readiness_item_blocks_start(k, READY_NOT_DONE), "a gate item blocks a start while not done");
        TEST_CHECK(!readiness_item_blocks_start(k, READY_OK), "a gate item that is ok blocks nothing");
        TEST_CHECK(!readiness_item_blocks_start(k, READY_CANNOT_YET), "a gate item that cannot yet be judged blocks nothing");
        TEST_CHECK(!readiness_item_blocks_start(k, READY_DELIBERATELY_OFF), "a gate item that is off blocks nothing");
    }
    static const char *const exec_keys[] = READINESS_EXEC_REFUSAL_KEYS;
    for (size_t i = 0; i < sizeof(exec_keys) / sizeof(exec_keys[0]); i++) {
        TEST_CHECK(readiness_item_blocks_start(exec_keys[i], READY_NOT_DONE), "an executor-refusal item blocks while not done");
        TEST_CHECK(!readiness_item_blocks_start(exec_keys[i], READY_OK), "an executor-refusal item that is ok blocks nothing");
    }
    /* The refusals the executor makes, by literal name (the macro above is the list under test, so it cannot pin itself). */
    static const char *const refused[] = { "thermo_count", "storage", "guard_max_temp", "guard_max_ramp", "autotune" };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        TEST_CHECK(readiness_item_blocks_start(refused[i], READY_NOT_DONE), "each refusal the executor makes blocks a start");
    }
    /* Items that advise only. */
    static const char *const advisory[] = { "network", "relays_assigned", "control_mode", "guard_cross_zone", "guard_min_temp",
                                             "calibration", "profile_saved", "hardware", "safety_commissioned", "storage_x", "cfg_fs" };
    for (size_t i = 0; i < sizeof(advisory) / sizeof(advisory[0]); i++) {
        TEST_CHECK(!readiness_item_blocks_start(advisory[i], READY_NOT_DONE), "an advisory item never blocks");
    }
    TEST_CHECK(!readiness_item_blocks_start(NULL, READY_NOT_DONE), "no key blocks nothing");
}

static void test_counted_items_apply_or_are_absent(void)
{
    TEST_SECTION("WIZ-A1 counted items: no zone they apply to reads deliberately off, never done and never to do");
    TEST_CHECK(readiness_zone_count_status(0, 0) == READY_DELIBERATELY_OFF, "no zone it applies to: off");
    TEST_CHECK(readiness_zone_count_status(2, 2) == READY_OK, "all counted zones done: ok");
    TEST_CHECK(readiness_zone_count_status(2, 1) == READY_NOT_DONE, "one counted zone not done: not done");
    TEST_CHECK(readiness_zone_count_status(1, 0) == READY_NOT_DONE, "the only counted zone not done: not done");
    /* A vent next to a PID heater: only the heater is counted (considered 1), so a heater with gains is done. */
    TEST_CHECK(readiness_zone_count_status(1, 1) == READY_OK, "a heater with gains next to an on/off vent: done");
}

static void test_relay_and_minimum_temperature_rules(void)
{
    TEST_SECTION("WIZ-A1 ruling 11 and 4: a heating zone without a relay is not done; a minimum above 0 is reported");
    /* is_heater, control_on, has_relay, converted */
    TEST_CHECK(readiness_zone_relay_ok(true, true, true, false), "heater, control on, relay: ok");
    TEST_CHECK(!readiness_zone_relay_ok(true, true, false, false), "heater, control on, NO relay: not done");
    TEST_CHECK(readiness_zone_relay_ok(true, false, false, false), "heater with control off needs no relay");
    TEST_CHECK(readiness_zone_relay_ok(true, true, false, true), "a zone converted to an aux output stays complete");
    TEST_CHECK(!readiness_zone_relay_ok(false, false, false, false), "an on/off device without its relay is not done");
    TEST_CHECK(readiness_zone_relay_ok(false, true, true, false), "an on/off device with its relay is ok");
    TEST_CHECK(!readiness_min_temp_is_bad(0.0f), "a minimum of 0 is fine");
    TEST_CHECK(!readiness_min_temp_is_bad(-10.0f), "a negative minimum is fine");
    TEST_CHECK(readiness_min_temp_is_bad(0.5f), "a minimum above 0 is reported");
    TEST_CHECK(readiness_min_temp_is_bad(100.0f), "a minimum of 100 is reported");
}

static void test_estop_text_is_one_sentence_everywhere(void)
{
    TEST_SECTION("WIZ-A1 ruling 8: the emergency stop sentence is the same in the start refusal and names step 9");
    set_fully_ready();
    s_fake_facts.estop_verified = false;
    char msg[READINESS_GATE_MSG_CAP];
    readiness_gate_block_t which = READINESS_GATE_OK;
    TEST_CHECK(readiness_gate_refuses_start(msg, sizeof(msg), &which), "an untested emergency stop still refuses a start");
    TEST_CHECK(which == READINESS_GATE_BLOCK_ESTOP_VERIFIED, "the refusal names the emergency stop item");
    TEST_CHECK(strstr(msg, READINESS_ESTOP_TEXT) != NULL, "the refusal carries the shared sentence");
    TEST_CHECK(strstr(READINESS_ESTOP_TEXT, "step 9") != NULL, "the sentence leads to step 9");
    TEST_CHECK(strstr(READINESS_ESTOP_TEXT, "/safety") == NULL, "and no longer to the safety page");
}

/* dashboard_exec_http.c embeds these messages verbatim into a JSON body,
 * WITHOUT escaping -- deliberately, because escaping would need a doubled
 * scratch buffer on the shared 8 KB httpd stack (the httpd-stack-blob class)
 * to guard against an input that cannot occur. "Cannot occur" has to be
 * enforced somewhere, or the first refusal message someone writes with a
 * quote in it produces malformed JSON that the dashboard's r.json() throws
 * on -- and the operator sees the Start button do nothing at all. This is
 * that enforcement. It also checks the message fits the buffer the HTTP
 * handler sizes for it. */
static void test_messages_are_json_safe(void)
{
    TEST_SECTION("every refusal message is JSON-safe and fits the response buffer (no escaping is done)");
    readiness_gate_block_t all[] = {
        READINESS_GATE_BLOCK_RECOVERY_MODE,
        READINESS_GATE_BLOCK_SAFETY_TRIP,
        READINESS_GATE_BLOCK_CRASH_REPORT,
        READINESS_GATE_BLOCK_ESTOP_VERIFIED,
        READINESS_GATE_BLOCK_CEILING_MISMATCH,
        READINESS_GATE_BLOCK_PICO_UPDATE,
        READINESS_GATE_BLOCK_CT_ATTRIBUTION,
        READINESS_GATE_BLOCK_STARTUP_GUARD9,
        READINESS_GATE_BLOCK_CT_LEAK_ALARM,
    };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        set_fully_ready();
        switch (all[i]) {
        case READINESS_GATE_BLOCK_RECOVERY_MODE: s_fake_facts.recovery_mode = true; break;
        case READINESS_GATE_BLOCK_SAFETY_TRIP: s_fake_facts.safety_trip_mask = 0x0040u; break;
        case READINESS_GATE_BLOCK_CRASH_REPORT: s_fake_facts.crash_have_record = true; break;
        case READINESS_GATE_BLOCK_CEILING_MISMATCH: s_fake_facts.ceiling_diverged = true; break;
        case READINESS_GATE_BLOCK_PICO_UPDATE: s_fake_facts.pico_update_blocked = true; break;
        case READINESS_GATE_BLOCK_CT_ATTRIBUTION: s_fake_facts.ct_attribution = READINESS_CT_ATTR_FAIL; break;
        case READINESS_GATE_BLOCK_STARTUP_GUARD9: s_fake_facts.guard9_startup_failed = true; break;
        case READINESS_GATE_BLOCK_CT_LEAK_ALARM: s_fake_facts.ct_leak_alarm_active = true; break;
        default: s_fake_facts.estop_verified = false; break;
        }
        char msg[READINESS_GATE_MSG_CAP];
        memset(msg, 0, sizeof(msg));
        readiness_gate_block_t which = readiness_gate_evaluate(&s_fake_facts, msg, sizeof(msg));
        TEST_CHECK(which == all[i], "precondition: the intended item is the one that blocked");
        TEST_CHECK(strchr(msg, '"') == NULL, "the message contains no double quote (it is not escaped)");
        TEST_CHECK(strchr(msg, '\\') == NULL, "the message contains no backslash (it is not escaped)");
        /* 191 chars + NUL is the most dashboard_exec_http.c's recovery_err[192]
         * can carry; a message longer than that would be silently truncated
         * mid-sentence in the operator's refusal. */
        TEST_CHECK(strlen(msg) < sizeof(msg) - 1,
                   "the message is not truncated by READINESS_GATE_MSG_CAP, the buffer the autotune start paths use");
        TEST_CHECK(strlen(msg) < 191, "the message fits the HTTP handler's 192-byte refusal buffer");
        TEST_CHECK(readiness_gate_item_key(which) != NULL, "the blocking item maps to an /api/readiness key");
    }
    TEST_CHECK(readiness_gate_item_key(READINESS_GATE_OK) == NULL,
               "READINESS_GATE_OK maps to no item key -- nothing blocked, nothing to point at");
}

/* fwbatch13 LOW-2: every profile-start caller sizes its refusal buffer from READINESS_GATE_MSG_CAP. */
static void test_start_callers_size_buffers_from_cap(void)
{
    TEST_SECTION("profile-start callers size err_msg from READINESS_GATE_MSG_CAP");
    static const struct { const char *rel; const char *needle; } files[] = {
        { "../drivers/bridge/uart_bridge_ext_control.c", "static char err_msg[READINESS_GATE_MSG_CAP];\n                err_msg[0] = '\\0';\n                bool ok = profile_executor_run" },
        { "../drivers/http/dashboard_exec_http.c", "static char err_msg[READINESS_GATE_MSG_CAP];\n    err_msg[0] = '\\0';" },
        { "../drivers/ui/ui_page_home_actions.c", "char err_msg[READINESS_GATE_MSG_CAP]" },
        { "../drivers/ui/ui_page_profile_detail.c", "char err_msg[READINESS_GATE_MSG_CAP]" },
    };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        char path[600];
        snprintf(path, sizeof(path), "%s", __FILE__);
        char *slash = strrchr(path, '/');
        char *bslash = strrchr(path, '\\');
        if (bslash && (!slash || bslash > slash)) slash = bslash;
        TEST_CHECK(slash != NULL, "cannot derive the test directory from __FILE__");
        if (!slash) return;
        snprintf(slash + 1, sizeof(path) - (size_t)(slash + 1 - path), "%s", files[i].rel);
        FILE *f = fopen(path, "rb");
        TEST_CHECK(f != NULL, "caller source readable");
        if (!f) return;
        static char src[600000];
        size_t n = fread(src, 1, sizeof(src) - 1, f);
        fclose(f);
        src[n] = 0;
        /* normalise CRLF so the multi-line needle matches */
        size_t w = 0;
        for (size_t r = 0; r < n; r++) if (src[r] != '\r') src[w++] = src[r];
        src[w] = 0;
        char msg[200];
        snprintf(msg, sizeof(msg), "%s sizes its readiness refusal buffer from READINESS_GATE_MSG_CAP", files[i].rel);
        TEST_CHECK(strstr(src, files[i].needle) != NULL, msg);
    }
}

int main(void)
{
    test_start_callers_size_buffers_from_cap();
    test_fully_ready_board_is_allowed();
    test_recovery_mode_alone_refuses();
    test_safety_trip_alone_refuses();
    test_crash_report_alone_refuses();
    test_estop_unverified_alone_refuses();
    test_ceiling_divergence_alone_refuses();
    test_pico_update_blocked_alone_refuses();
    test_guard9_startup_failure_alone_refuses();
    test_ct_leak_alarm_alone_refuses();
    test_acknowledged_crash_does_not_block();
    test_link_down_is_not_this_gates_refusal();
    test_item_class_trip_is_runtime_and_gate_still_refuses();
    test_trip_message_names_the_latched_reasons();
    test_null_facts_are_not_a_green_light();
    test_no_message_buffer_does_not_change_the_decision();
    test_gate_and_display_agree_over_the_cross_product();
    test_ct_attribution_fail_alone_refuses();
    test_ct_attribution_non_fail_verdicts_do_not_block();
    test_gate_keys_match_the_api_item_keys();
    test_messages_are_json_safe();
    test_blocks_start_follows_the_gate_and_the_executor_refusals();
    test_counted_items_apply_or_are_absent();
    test_relay_and_minimum_temperature_rules();
    test_estop_text_is_one_sentence_everywhere();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
