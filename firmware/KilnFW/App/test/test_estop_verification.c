// Host tests for App/drivers/safety/estop_verification.c -- the persisted
// record of whether an operator has run the E-stop bench verification
// procedure (firmware/SaftyFW/README.md).
//
// estop_verification.c is #included directly (same convention as
// test_crash_report.c's #include of crash_report.c) so this file can reach
// its static load()/persist() helpers and exercise a genuine round trip
// through fake_kv.h's RAM-backed hal_kv fake.
#include <stddef.h>
#include <string.h>

#include "test_common.h"

#include "esp_err.h"
#include "fake_kv.h"

#include "../drivers/safety/estop_verification.c"
#include "safety_link.h"

extern void test_safety_cfg_store_stage_page_for_kiln_cfg_store_test(size_t page_idx, bool more, const uint16_t *ids,
                                                                      const uint16_t *vals, size_t n);
extern void test_safety_cfg_store_reset_for_kiln_cfg_store_test(void);

static void reset_all(void)
{
    fake_kv_reset_all();
    fake_kv_set_write_safe_here(true);
    hal_kv_init_partition(KILN_NVS_PARTITION);
    estop_verification_init(); /* resets the RAM copies of "seen" and "verified" from the (empty) store */
}

/* A power cycle: RAM is lost, the store is kept. */
static void power_cycle(void)
{
    estop_verification_init();
}

/* One poll pass as safety_poll_task does it: note the input, then the flash-worker job if a write is owed. */
static void poll_pass(bool link_up, bool pressed)
{
    estop_verification_note_input(link_up, pressed);
    if (estop_verification_seen_write_owed()) {
        (void)estop_verification_seen_write();
    }
}

static void test_unverified_by_default(void)
{
    TEST_SECTION("estop_verification -- reads unverified before any confirmation");
    reset_all();
    TEST_CHECK(estop_verification_is_verified() == false, "no record yet -- unverified");
}

static void test_confirm_sets_verified_and_survives_reload(void)
{
    TEST_SECTION("estop_verification -- confirm() persists, a fresh load sees it too");
    reset_all();
    esp_err_t err = estop_verification_confirm();
    TEST_CHECK(err == ESP_OK, "confirm() succeeds against a healthy fake_kv backend");
    TEST_CHECK(estop_verification_is_verified() == true, "verified immediately after confirm()");

    // A second, independent load call (not just re-reading a cached RAM
    // value) -- proves this is a real NVS round trip, same discipline
    // test_crash_report.c's "survives reload" tests use.
    estop_verif_record_t rec;
    memset(&rec, 0, sizeof(rec));
    TEST_CHECK(load(&rec) == true, "load() finds the persisted record");
    TEST_CHECK(rec.verified == 1u, "the persisted record itself says verified");
}

static void test_clear_reverts_to_unverified(void)
{
    TEST_SECTION("estop_verification -- clear() reverts a verified record to unverified");
    reset_all();
    TEST_CHECK(estop_verification_confirm() == ESP_OK, "confirmed first");
    TEST_CHECK(estop_verification_is_verified() == true, "verified before clear()");

    esp_err_t err = estop_verification_clear();
    TEST_CHECK(err == ESP_OK, "clear() succeeds");
    TEST_CHECK(estop_verification_is_verified() == false, "unverified after clear()");
}

static void test_clear_on_already_unverified_is_a_harmless_no_op(void)
{
    TEST_SECTION("estop_verification -- clear() with no standing record does not fail or fabricate one");
    reset_all();
    TEST_CHECK(estop_verification_is_verified() == false, "unverified before clear()");
    esp_err_t err = estop_verification_clear();
    TEST_CHECK(err == ESP_OK, "clearing an already-unverified record is not an error");
    TEST_CHECK(estop_verification_is_verified() == false, "still unverified after clearing nothing");
}

static void test_corrupt_version_reads_as_unverified(void)
{
    TEST_SECTION("estop_verification -- a record with an unrecognised version reads unverified, "
                 "never a stale true");
    reset_all();
    TEST_CHECK(estop_verification_confirm() == ESP_OK, "confirmed");
    TEST_CHECK(estop_verification_is_verified() == true, "verified before corruption");

    // Simulate a future/incompatible layout landing in this slot -- same
    // "version mismatch is treated as no record" fail-safe direction
    // crash_report.c's record_valid() uses.
    estop_verif_record_t bad;
    bad.version = ESTOP_VERIF_RECORD_VERSION + 1u;
    bad.verified = 1u;
    esp_err_t perr = persist(&bad);
    TEST_CHECK(perr == ESP_OK, "the malformed record itself writes fine -- corruption is about "
                              "meaning, not I/O");
    TEST_CHECK(estop_verification_is_verified() == false,
               "an unrecognised version reads unverified even though the stored byte says verified=1 -- "
               "fail-safe, not fail-open");
}

// 2026-09-09 (opus review defect A). estop_verification_clear() used to
// report ESP_OK on the strength of the erase/commit return code alone, and
// safety_cfg_http.c's apply_pairs() discarded even that. CLAUDE.md's
// standing rule from docs/audits/boot_guard_recovery_loop_2026-09-08.md is
// that an NVS write on this board can report success while the persisted
// value never changes -- so the clear is now confirmed by READ-BACK, with
// one bounded retry. fake_kv_script_silent_erase_noops() models exactly
// that lie (an honest failure would exit on the return code and never reach
// the read-back at all).
static void test_clear_refuses_to_report_success_when_the_erase_lies(void)
{
    TEST_SECTION("estop_verification -- clear() refuses success when the record still reads verified "
                 "after an erase that claimed HAL_OK");
    reset_all();
    TEST_CHECK(estop_verification_confirm() == ESP_OK, "confirmed first");
    TEST_CHECK(estop_verification_is_verified() == true, "verified before clear()");

    // Both the first attempt AND the bounded retry lie.
    fake_kv_script_silent_erase_noops(2u);
    esp_err_t err = estop_verification_clear();
    TEST_CHECK(err != ESP_OK,
               "clear() reports FAILURE when the record still reads verified after both attempts -- "
               "a return-code-only clear would have reported ESP_OK here, leaving a standing "
               "'confirmed by operator' record alive across an estop_active_level commit");
    TEST_CHECK(estop_verification_is_verified() == true,
               "and the record is indeed still verified -- the failure report is truthful, not "
               "defensive noise");
}

static void test_clear_retry_recovers_a_single_lying_erase(void)
{
    TEST_SECTION("estop_verification -- clear()'s bounded retry recovers when only the first erase "
                 "lies (the check is discriminating, not vacuously failing)");
    reset_all();
    TEST_CHECK(estop_verification_confirm() == ESP_OK, "confirmed first");

    fake_kv_script_silent_erase_noops(1u);
    esp_err_t err = estop_verification_clear();
    TEST_CHECK(err == ESP_OK, "clear() succeeds once the retry genuinely lands");
    TEST_CHECK(estop_verification_is_verified() == false, "and the record really is gone");
}

static void test_confirm_never_seen_is_refused(void)
{
    TEST_SECTION("ESTOPWIRE -- never seen pressed: a confirmation is refused, nothing is written");
    reset_all();
    poll_pass(true, false); /* only ever seen released */
    TEST_CHECK(estop_verification_seen_pressed() == false, "not seen");
    TEST_CHECK(estop_verification_confirm_checked(true, false) == ESTOP_CONFIRM_NOT_SEEN, "refused: not seen");
    TEST_CHECK(estop_verification_is_verified() == false, "and not verified");
    TEST_CHECK(estop_verification_refusal_words(ESTOP_CONFIRM_NOT_SEEN) != NULL, "there is a plain sentence");
}

static void test_seen_then_released_confirms_and_uses_up_the_record(void)
{
    TEST_SECTION("ESTOPWIRE -- seen pressed, now released, link up: confirmed; the record is used up");
    reset_all();
    poll_pass(true, true);
    TEST_CHECK(estop_verification_seen_pressed() == true, "seen");
    TEST_CHECK(estop_verification_seen_write_owed() == false, "and written to flash (job ran)");
    TEST_CHECK(estop_verification_confirm_checked(true, false) == ESTOP_CONFIRM_OK, "confirmed");
    TEST_CHECK(estop_verification_is_verified() == true, "verified");
    TEST_CHECK(estop_verification_seen_pressed() == false, "the seen record is used up in RAM");
    poll_pass(true, false); /* the owed use-up write */
    power_cycle();
    TEST_CHECK(estop_verification_seen_pressed() == false, "and used up in flash too");
    TEST_CHECK(estop_verification_is_verified() == true, "a verified kiln stays verified over a power cycle");
}

static void test_seen_and_still_pressed_is_refused(void)
{
    TEST_SECTION("ESTOPWIRE -- seen pressed and still pressed: refused");
    reset_all();
    poll_pass(true, true);
    TEST_CHECK(estop_verification_confirm_checked(true, true) == ESTOP_CONFIRM_STILL_PRESSED, "refused: still pressed");
    TEST_CHECK(estop_verification_is_verified() == false, "not verified");
    TEST_CHECK(estop_verification_seen_pressed() == true, "the seen record is kept for the next try");
}

static void test_link_down_is_refused_and_never_records_seen(void)
{
    TEST_SECTION("ESTOPWIRE -- link down: pressed is not recorded, and a confirmation is refused");
    reset_all();
    poll_pass(false, true);
    TEST_CHECK(estop_verification_seen_pressed() == false, "a pressed reading with the link down is not 'seen'");
    poll_pass(true, true);
    TEST_CHECK(estop_verification_confirm_checked(false, false) == ESTOP_CONFIRM_NO_LINK, "link down: refused");
    TEST_CHECK(estop_verification_is_verified() == false, "not verified");
}

static void test_seen_survives_a_power_cycle(void)
{
    TEST_SECTION("ESTOPWIRE -- seen pressed survives a power cycle (breaker off to fit the wire)");
    reset_all();
    poll_pass(true, true);
    power_cycle();
    TEST_CHECK(estop_verification_seen_pressed() == true, "still seen after the power cycle");
    TEST_CHECK(estop_verification_confirm_checked(true, false) == ESTOP_CONFIRM_OK, "and confirms when released");
}

static void test_flash_write_failure_is_retried_and_lost_on_power_cycle(void)
{
    TEST_SECTION("ESTOPWIRE -- a failed flash write keeps the write owed and is retried; lost on a power cycle");
    reset_all();
    fake_kv_script_next_write_status(HAL_IO);
    estop_verification_note_input(true, true);
    TEST_CHECK(estop_verification_seen_write_owed() == true, "owed after the seen change");
    TEST_CHECK(estop_verification_seen_write() != ESP_OK, "the write fails");
    TEST_CHECK(estop_verification_seen_write_owed() == true, "still owed after the failure");
    TEST_CHECK(estop_verification_seen_pressed() == true, "RAM still says seen until power is lost");
    TEST_CHECK(estop_verification_seen_write() == ESP_OK, "the retry succeeds");
    TEST_CHECK(estop_verification_seen_write_owed() == false, "no longer owed");

    reset_all();
    fake_kv_script_next_write_status(HAL_IO);
    estop_verification_note_input(true, true);
    (void)estop_verification_seen_write();
    power_cycle();
    TEST_CHECK(estop_verification_seen_pressed() == false, "a write that never landed reads as not seen after a power cycle");
    TEST_CHECK(estop_verification_confirm_checked(true, false) == ESTOP_CONFIRM_NOT_SEEN, "so it is refused");
}

static void test_already_verified_writes_nothing(void)
{
    TEST_SECTION("ESTOPWIRE -- an already verified kiln stays verified and never writes 'seen'");
    reset_all();
    TEST_CHECK(estop_verification_confirm() == ESP_OK, "verified before the update");
    power_cycle();
    unsigned before = fake_kv_set_call_count();
    poll_pass(true, true);
    poll_pass(true, false);
    TEST_CHECK(estop_verification_is_verified() == true, "still verified");
    TEST_CHECK(estop_verification_seen_write_owed() == false && fake_kv_set_call_count() == before,
               "no flash write for a verified kiln");
}

static void test_clear_also_clears_seen(void)
{
    TEST_SECTION("ESTOPWIRE -- whatever clears the verification also clears 'seen'");
    reset_all();
    poll_pass(true, true);
    TEST_CHECK(estop_verification_confirm_checked(true, false) == ESTOP_CONFIRM_OK, "confirmed");
    poll_pass(true, true); /* verified: nothing recorded */
    TEST_CHECK(estop_verification_clear() == ESP_OK, "cleared");
    poll_pass(true, false);
    power_cycle();
    TEST_CHECK(estop_verification_is_verified() == false && estop_verification_seen_pressed() == false,
               "neither verified nor seen after a clear");
    TEST_CHECK(estop_verification_confirm_checked(true, false) == ESTOP_CONFIRM_NOT_SEEN,
               "so a new confirmation needs the input seen pressed again");
}

static void test_unreadable_seen_record_means_not_seen(void)
{
    TEST_SECTION("ESTOPWIRE -- a missing or unreadable 'seen' record means not seen");
    reset_all();
    poll_pass(true, true);
    estop_verif_record_t bad = {.version = ESTOP_VERIF_RECORD_VERSION + 1u, .verified = 1u};
    TEST_CHECK(persist_key(NVS_KEY_ESTOP_SEEN, &bad) == ESP_OK, "plant a wrong-version record");
    power_cycle();
    TEST_CHECK(estop_verification_seen_pressed() == false, "read as not seen");
}

static void seed_pico_polarity(uint16_t value)
{
    uint16_t ids[] = { 0x0212u };
    uint16_t vals[1];
    vals[0] = value;
    test_safety_cfg_store_reset_for_kiln_cfg_store_test();
    test_safety_cfg_store_stage_page_for_kiln_cfg_store_test(0, false, ids, vals, 1);
    SafetyLinkClass fake_link;
    memset(&fake_link, 0, sizeof(fake_link));
    (void)safety_cfg_store_refetch(&fake_link, 0x00CC);
}

static void test_verified_board_answers_ok_and_writes_nothing(void)
{
    TEST_SECTION("ESTOPWIRE M2 -- a confirmation on an already verified board answers ok and writes nothing");
    reset_all();
    TEST_CHECK(estop_verification_confirm() == ESP_OK, "verified");
    power_cycle();
    unsigned before = fake_kv_set_call_count();
    TEST_CHECK(estop_verification_confirm_checked(false, true) == ESTOP_CONFIRM_OK,
               "even with the link down and the input pressed, a lost reply can be retried: ok");
    TEST_CHECK(estop_verification_confirm_checked(true, false) == ESTOP_CONFIRM_OK && fake_kv_set_call_count() == before,
               "ok again, and no flash write at all");
    TEST_CHECK(!estop_verification_seen_write_owed(), "no seen write is owed either");
}

static void test_old_safety_processor_blocks_confirmation(void)
{
    TEST_SECTION("ESTOPWIRE L2 -- a safety processor that still holds the retired polarity 1 blocks the confirmation");
    reset_all();
    seed_pico_polarity(0);
    TEST_CHECK(estop_verification_safety_old_words() == NULL, "a value of 0 changes nothing");
    test_safety_cfg_store_reset_for_kiln_cfg_store_test();
    TEST_CHECK(estop_verification_safety_old_words() == NULL, "an unknown value (nothing fetched yet) changes nothing");
    poll_pass(true, true);
    poll_pass(true, false);
    seed_pico_polarity(1);
    const char *w = estop_verification_safety_old_words();
    TEST_CHECK(w != NULL && strstr(w, "Update the safety processor") != NULL, "a value of 1 says: update the safety processor first");
    TEST_CHECK(estop_verification_confirm_checked(true, false) == ESTOP_CONFIRM_SAFETY_OLD, "the confirmation is refused");
    TEST_CHECK(estop_verification_refusal_words(ESTOP_CONFIRM_SAFETY_OLD) == w || strcmp(estop_verification_refusal_words(ESTOP_CONFIRM_SAFETY_OLD), w) == 0,
               "with the same text");
    TEST_CHECK(estop_verification_is_verified() == false, "nothing was recorded");
    seed_pico_polarity(0);
    TEST_CHECK(estop_verification_confirm_checked(true, false) == ESTOP_CONFIRM_OK, "after the update (value 0) it confirms");
    TEST_CHECK(estop_verification_allows_start(), "confirmed and value 0: the start gate passes");
    seed_pico_polarity(1);
    TEST_CHECK(estop_verification_safety_old_words() != NULL && estop_verification_is_verified(),
               "a board verified earlier still reports the old-processor text (the readiness item reads not done from it)");
    TEST_CHECK(!estop_verification_allows_start(), "and the start gate refuses too, the same verdict as the readiness item");
    test_safety_cfg_store_reset_for_kiln_cfg_store_test();
}

void run_test_estop_verification(void)
{
    test_verified_board_answers_ok_and_writes_nothing();
    test_old_safety_processor_blocks_confirmation();
    test_confirm_never_seen_is_refused();
    test_seen_then_released_confirms_and_uses_up_the_record();
    test_seen_and_still_pressed_is_refused();
    test_link_down_is_refused_and_never_records_seen();
    test_seen_survives_a_power_cycle();
    test_flash_write_failure_is_retried_and_lost_on_power_cycle();
    test_already_verified_writes_nothing();
    test_clear_also_clears_seen();
    test_unreadable_seen_record_means_not_seen();
    test_unverified_by_default();
    test_confirm_sets_verified_and_survives_reload();
    test_clear_reverts_to_unverified();
    test_clear_on_already_unverified_is_a_harmless_no_op();
    test_corrupt_version_reads_as_unverified();
    test_clear_refuses_to_report_success_when_the_erase_lies();
    test_clear_retry_recovers_a_single_lying_erase();

    fake_kv_reset_all(); // leave shared fake state as every other test file in this binary expects
}
