// test_update_task_picoupd.c -- PICOUPD (owner_judge2 findings N and Q). update_task.c cannot be host-compiled
// (FreeRTOS, pico flash), so this has two halves:
//  1. A flash model driven by the REAL bootloader/metadata.c (pack, find_latest_ab, plan_write, decide_boot,
//     decide_rollback) that replays the update sequence in the order update_task.c's process_begin uses (STAGED record
//     first, then erase, then data, then END) and cuts the power at every point, including inside the record write.
//  2. Source scans of update_task.c pinning that order, the rollback transfer gate, and the complete-transfer limit.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"

#include "crc32.h"
#include "metadata.h"

enum { MAINSZ = BOOTLOADER_METADATA_FLASH_SIZE };
static uint8_t g_main[MAINSZ], g_backup[MAINSZ];
static bool g_spare_complete;  // spare slot holds a complete checked image
static bool g_spare_erased_partly; // spare slot damaged by an interrupted erase/transfer

static void flash_reset(void)
{
    memset(g_main, 0xFF, sizeof g_main);
    memset(g_backup, 0xFF, sizeof g_backup);
    g_spare_complete = false;
    g_spare_erased_partly = false;
}

static void prog(uint8_t *dst, const uint8_t *rec, size_t n)
{
    for (size_t i = 0; i < n; i++) dst[i] &= rec[i];
}

// cut: 0 = complete, 1 = power cut before anything is written, 2 = torn record (first 100 bytes programmed),
// 3 = (wrap only) cut after the backup copy and the erase, before the record is written.
static size_t read_latest(bootloader_metadata_t *m)
{
    return bootloader_metadata_find_latest_ab(g_main, g_backup, m);
}

static void persist(bootloader_metadata_t *meta, int cut)
{
    bootloader_metadata_t cur;
    size_t latest = read_latest(&cur);
    size_t nxt = bootloader_metadata_next_write_slot(latest); // same argument as update_task_persist_metadata()
    bool erased = true;
    if (nxt < BOOTLOADER_METADATA_SLOTS_PER_SECTOR) {
        for (size_t i = 0; i < BOOTLOADER_METADATA_RECORD_LEN; i++)
            if (g_main[nxt * BOOTLOADER_METADATA_RECORD_LEN + i] != 0xFF) erased = false;
    }
    bootloader_metadata_write_plan_t plan = bootloader_metadata_plan_write(latest, erased);
    if (cut == 1) return;
    meta->seq = (latest == BOOTLOADER_METADATA_NO_SLOT) ? 1u : cur.seq + 1u;
    uint8_t rec[BOOTLOADER_METADATA_RECORD_LEN];
    bootloader_metadata_pack(meta, rec);
    if (plan.needs_backup && latest != BOOTLOADER_METADATA_NO_SLOT) {
        uint8_t old[BOOTLOADER_METADATA_RECORD_LEN];
        bootloader_metadata_pack(&cur, old);
        memset(g_backup, 0xFF, sizeof g_backup);
        prog(g_backup, old, sizeof old);
    }
    if (plan.needs_erase) memset(g_main, 0xFF, sizeof g_main);
    if (cut == 3) return;
    prog(g_main + plan.slot * BOOTLOADER_METADATA_RECORD_LEN, rec, cut == 2 ? 100u : sizeof rec);
}

static void meta_init_both_valid(void)
{
    flash_reset();
    bootloader_metadata_t m;
    memset(&m, 0, sizeof m);
    m.format_version = BOOTLOADER_METADATA_FORMAT_VERSION;
    m.active_slot = BOOTLOADER_SLOT_A;
    m.slots[BOOTLOADER_SLOT_A].state = BOOTLOADER_SLOT_VALID;
    m.slots[BOOTLOADER_SLOT_A].length = 1000;
    m.slots[BOOTLOADER_SLOT_A].crc32 = 0x1111u;
    m.slots[BOOTLOADER_SLOT_B].state = BOOTLOADER_SLOT_VALID;
    m.slots[BOOTLOADER_SLOT_B].length = 900;
    m.slots[BOOTLOADER_SLOT_B].crc32 = 0x2222u;
    persist(&m, 0);
}

// The sequence of update_task.c process_begin AFTER the fix: STAGED record, then erase.
// `order_fixed` false replays the old order (erase, then record) to show the failure the fix removes.
// stop_after: 0 = full; steps: 1 record, 2 erase, 3 data, 4 last block (no END), 5 END (PENDING_VERIFY)
static void run_update(bool order_fixed, int rec_cut, int stop_after)
{
    bootloader_metadata_t m;
    size_t latest = read_latest(&m);
    (void)latest;
    uint8_t target = (uint8_t)(1u - m.active_slot);
    bootloader_metadata_t staged = m;
    memset(&staged.slots[target], 0, sizeof staged.slots[target]);
    staged.slots[target].state = BOOTLOADER_SLOT_STAGED;
    if (order_fixed) {
        persist(&staged, rec_cut);
        if (stop_after == 1) return;
        g_spare_erased_partly = true; // erase in progress is cut: slot is damaged
        if (stop_after == 2) return;
    } else {
        g_spare_erased_partly = true; // erase first
        if (stop_after == 2) return;
        persist(&staged, rec_cut);
        if (stop_after == 1) return;
    }
    if (stop_after == 3 || stop_after == 4) return; // transfer / after last block, no END
    g_spare_erased_partly = false;
    g_spare_complete = true;
    bootloader_metadata_t done = staged;
    done.slots[target].state = BOOTLOADER_SLOT_PENDING_VERIFY;
    done.slots[target].length = 900;
    done.slots[target].crc32 = 0x3333u;
    persist(&done, 0);
}

// After the cut: restart, running slot must still start; rollback must be refused unless the spare is a complete
// image; and a new transfer must work.
static void check_after_cut(const char *what, bool expect_rollback_refused)
{
    bootloader_metadata_t m;
    size_t latest = read_latest(&m);
    TEST_CHECK(latest != BOOTLOADER_METADATA_NO_SLOT, what);
    bootloader_boot_decision_t d = bootloader_decide_boot(&m);
    TEST_CHECK(d.bootable && d.chosen_slot == BOOTLOADER_SLOT_A, "running slot still starts");
    bootloader_rollback_decision_t r = bootloader_decide_rollback(&m, m.active_slot);
    if (expect_rollback_refused) {
        TEST_CHECK(!r.allowed, "rollback refused: spare is not a complete checked image");
    } else {
        TEST_CHECK(r.allowed, "rollback allowed: spare complete");
    }
    // the "bad outcome" the fix removes: rollback allowed onto a damaged slot
    TEST_CHECK(!(r.allowed && g_spare_erased_partly), "never rolls back onto a damaged slot");
    // a new transfer works: begin again from this state
    g_spare_erased_partly = false;
    run_update(true, 0, 0);
    bootloader_metadata_t after;
    read_latest(&after);
    TEST_CHECK(after.slots[1].state == BOOTLOADER_SLOT_PENDING_VERIFY, "a new transfer completes after the cut");
}

static void test_old_order_fails(void)
{
    TEST_SECTION("PICOUPD: old order (erase, then record) strands the board");
    meta_init_both_valid();
    run_update(false, 0, 2); // cut during the erase, record never written
    bootloader_metadata_t m;
    read_latest(&m);
    bootloader_rollback_decision_t r = bootloader_decide_rollback(&m, m.active_slot);
    TEST_CHECK(r.allowed && g_spare_erased_partly, "old order: rollback allowed onto the damaged slot (the bug)");
}

static void test_cuts(void)
{
    TEST_SECTION("PICOUPD: power cut before the record write");
    meta_init_both_valid();
    run_update(true, 1, 1);
    check_after_cut("record not written", false); // nothing erased yet, spare still VALID and intact
    // (spare intact because the erase never started)

    TEST_SECTION("PICOUPD: power cut between the record and the erase");
    meta_init_both_valid();
    run_update(true, 0, 1);
    { bootloader_metadata_t m; read_latest(&m); TEST_CHECK(m.slots[1].state == BOOTLOADER_SLOT_STAGED, "STAGED recorded"); }
    check_after_cut("record then cut", true);

    TEST_SECTION("PICOUPD: power cut during the erase");
    meta_init_both_valid();
    run_update(true, 0, 2);
    check_after_cut("erase cut", true);

    TEST_SECTION("PICOUPD: power cut during the transfer");
    meta_init_both_valid();
    run_update(true, 0, 3);
    check_after_cut("transfer cut", true);

    TEST_SECTION("PICOUPD: power cut after the last block, before the end command");
    meta_init_both_valid();
    run_update(true, 0, 4);
    check_after_cut("complete, no END", true);

    TEST_SECTION("PICOUPD: after the end command the spare is a complete image, rollback allowed");
    meta_init_both_valid();
    run_update(true, 0, 0);
    { bootloader_metadata_t m; read_latest(&m);
      TEST_CHECK(bootloader_decide_rollback(&m, m.active_slot).allowed, "complete spare is a valid rollback target"); }
}

static void test_cut_inside_record_write(void)
{
    TEST_SECTION("PICOUPD: cut inside the record write (torn record, then wrap with backup)");
    meta_init_both_valid();
    run_update(true, 2, 1); // torn STAGED record: previous record (both VALID) stays latest
    {
        bootloader_metadata_t m; read_latest(&m);
        TEST_CHECK(m.slots[1].state == BOOTLOADER_SLOT_VALID && m.slots[0].state == BOOTLOADER_SLOT_VALID,
                   "torn record ignored, previous record read");
        TEST_CHECK(bootloader_decide_boot(&m).bootable, "running slot starts after torn record");
        // nothing was erased (record write precedes the erase), so the spare is still intact
        TEST_CHECK(!g_spare_erased_partly, "erase not started when the record write was cut");
    }
    // retry from there: a new transfer works (target slot was torn, wrap path)
    run_update(true, 0, 0);
    { bootloader_metadata_t m; read_latest(&m); TEST_CHECK(m.slots[1].state == BOOTLOADER_SLOT_PENDING_VERIFY, "transfer after torn record"); }

    // fill the log so the next write wraps; cut after backup+erase, before the record: backup supplies the record
    meta_init_both_valid();
    for (int i = 0; i < 15; i++) { bootloader_metadata_t m; read_latest(&m); m.boot_attempts = (uint8_t)(i & 1); persist(&m, 0); }
    run_update(true, 3, 1);
    {
        bootloader_metadata_t m;
        size_t l = read_latest(&m);
        TEST_CHECK(l != BOOTLOADER_METADATA_NO_SLOT, "wrap cut after erase: backup copy still gives a record");
        TEST_CHECK(bootloader_decide_boot(&m).bootable, "running slot starts after wrap cut");
    }
    run_update(true, 0, 0);
    { bootloader_metadata_t m; read_latest(&m); TEST_CHECK(m.slots[1].state == BOOTLOADER_SLOT_PENDING_VERIFY, "transfer after wrap cut"); }
}

// --- source scans of update_task.c ------------------------------------------------------------------------------
static const char *CAND[] = {"../src/tasks/update_task.c", "src/tasks/update_task.c", "firmware/SaftyFW/src/tasks/update_task.c"};

static const char *find_from(const char *s, const char *needle)
{
    return s ? strstr(s, needle) : NULL;
}

static void test_source_order(void)
{
    TEST_SECTION("PICOUPD: update_task.c order and gates (source scan)");
    char *src = test_read_source_anchored(__FILE__, CAND[0], CAND, 3);
    TEST_CHECK(src != NULL, "update_task.c readable");
    if (!src) return;
    const char *begin = strstr(src, "static void update_task_process_begin(");
    TEST_CHECK(begin != NULL, "process_begin found");
    const char *rec = find_from(begin, "meta.slots[s_target_slot].state = BOOTLOADER_SLOT_STAGED;");
    const char *per = find_from(rec, "update_task_persist_metadata(&meta, latest)");
    const char *er = find_from(begin, "update_task_erase_slot(s_slot_flash_offset");
    TEST_CHECK(rec && per && er && per < er, "STAGED record is persisted BEFORE the first erase");
    const char *feed1 = find_from(rec, "watchdog_task_feed_if_all_within_deadline()");
    const char *feed2 = find_from(per, "watchdog_task_feed_if_all_within_deadline()");
    TEST_CHECK(feed1 && per && feed1 < per, "the watchdog is fed right before the STAGED record write");
    TEST_CHECK(feed2 && er && feed2 < er, "the watchdog is fed between the STAGED record write and the first erase");
    // the STAGED persist must not be repeated after the erase (single, early)
    TEST_CHECK(er && !find_from(er, "BOOTLOADER_SLOT_STAGED;"), "no STAGED write after the erase");

    const char *rb = strstr(src, "bool update_task_request_rollback(");
    const char *tg = find_from(rb, "update_task_transfer_active()");
    const char *dec = find_from(rb, "bootloader_decide_rollback(&meta");
    TEST_CHECK(tg && dec && tg < dec, "rollback refuses during a transfer, before the slot decision");

    const char *pp = strstr(src, "static void update_task_periodic_status(void)");
    const char *lim = find_from(pp, "s_complete_wait_ticks");
    const char *cap = find_from(lim, "UPDATE_STATUS_ERR_RETRANSMIT_CAP");
    const char *gaps = find_from(pp, "update_received_ranges_find_gaps");
    TEST_CHECK(lim && cap && gaps && cap < gaps, "complete-but-never-ended transfer aborts with the retransmit-cap message");
    TEST_CHECK(find_from(src, "UPDATE_COMPLETE_WAIT_LIMIT_MS  60000u") != NULL && find_from(pp, ">= UPDATE_COMPLETE_WAIT_LIMIT_MS") != NULL, "limit is 60 s and is compared");
    free(src);
}

void run_test_update_task_picoupd(void)
{
    test_old_order_fails();
    test_cuts();
    test_cut_inside_record_write();
    test_source_order();
}
