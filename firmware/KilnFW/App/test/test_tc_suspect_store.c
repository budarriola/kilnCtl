// Host tests for tc_suspect_store.c (docs/WITNESS_CONE_PLAN.md decision 70): the per-zone suspect-thermocouple latch. Set (run-end note), persist
// (one atomic write, reboot round trip), block (start refusal names the zone), clear (a) "repaired / checked OK", clear (b) a changed
// thermocouple, mode of failure (power loss mid-write leaves the old file), backup import/snapshot, factory erase, fail-open.
// The driver is #included so the static state is reachable (same convention as test_witness_offsets_store.c).
#ifdef _WIN32
#include <direct.h>
#define TSS_RMDIR(p) _rmdir(p)
#define TSS_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define TSS_RMDIR(p) rmdir(p)
#define TSS_MKDIR(p) mkdir((p), 0755)
#endif

#include <stdio.h>
#include <string.h>

#include "test_common.h"

#include "esp_err.h"

#include "cfg_fs.h"
#include "pref_cfg_fs.h"

extern uint32_t g_bi_live_meaning[3]; /* the live stamps zones_config_witness_meaning() answers (test_backup_import.c) */
#define s_live g_bi_live_meaning

#include "../drivers/persist/tc_suspect_store.c"

#define TSS_SCRATCH_BASE "cfg_fs_test_tc_suspect"

static int s_tss_writes;
static bool s_tss_fail_after_n; /* when set, the write fails (a power loss: the atomic write never completes) */

static esp_err_t tss_write(const char *rel_path, const void *data, size_t len)
{
    s_tss_writes++;
    if (s_tss_fail_after_n) return ESP_FAIL;
    return cfg_fs_write_atomic(rel_path, data, len);
}

static void tss_scratch_clean(void)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/.tmp/%s", TSS_SCRATCH_BASE, TC_SUSPECT_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/%s", TSS_SCRATCH_BASE, TC_SUSPECT_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/.tmp", TSS_SCRATCH_BASE);
    TSS_RMDIR(path);
    TSS_RMDIR(TSS_SCRATCH_BASE);
}

static void tss_mount_fresh(void)
{
    cfg_fs_deinit();
    tss_scratch_clean();
    TSS_MKDIR(TSS_SCRATCH_BASE);
    pref_cfg_fs_reset_write_fn_for_test();
    TEST_CHECK(cfg_fs_init(TSS_SCRATCH_BASE, NULL) == ESP_OK, "setup: the scratch cfg mounts");
    tc_suspect_reset_for_test();
    memset(s_live, 0, sizeof(s_live));
    s_tss_writes = 0;
    s_tss_fail_after_n = false;
    pref_cfg_fs_set_write_fn(tss_write);
}

static void tss_unmount(void)
{
    pref_cfg_fs_reset_write_fn_for_test();
    cfg_fs_deinit();
    tss_scratch_clean();
    tc_suspect_reset_for_test();
}

static const uint32_t kStamp[3] = { 0x1111u, 0x2222u, 0x3333u };

static esp_err_t tss_report(const uint32_t m[3])
{
    memcpy(s_live, m, sizeof(s_live));
    return tc_suspect_zones_changed(m, 3, 0u);
}

/* boot: reset RAM (power cycle), read the file, report the stamps */
static void tss_reboot(const uint32_t m[3])
{
    tc_suspect_reset_for_test();
    (void)tc_suspect_store_start();
    (void)tss_report(m);
}

static void test_tss_validator(void)
{
    TEST_SECTION("tc suspect: validator");
    tc_suspect_blob_t b;
    memset(&b, 0, sizeof(b));
    b.version = TC_SUSPECT_VERSION;
    b.zone_count = TC_SUSPECT_MAX_ZONES;
    TEST_CHECK(tc_suspect_blob_validate(&b, sizeof(b)), "an empty blob validates");
    b.zone[1].state = TC_SUSPECT_BLOCK;
    b.zone[1].meaning = 7u;
    TEST_CHECK(tc_suspect_blob_validate(&b, sizeof(b)), "a latched zone with a stamp validates");
    TEST_CHECK(!tc_suspect_blob_validate(&b, sizeof(b) - 1), "wrong size refused");
    TEST_CHECK(!tc_suspect_blob_validate(NULL, sizeof(b)), "NULL refused");
    tc_suspect_blob_t t = b;
    t.version = 2;
    TEST_CHECK(!tc_suspect_blob_validate(&t, sizeof(t)), "unknown version refused");
    t = b;
    t.zone[1].meaning = 0;
    TEST_CHECK(!tc_suspect_blob_validate(&t, sizeof(t)), "a latched zone with no stamp refused");
    t = b;
    t.zone[0].meaning = 5u;
    TEST_CHECK(!tc_suspect_blob_validate(&t, sizeof(t)), "a stamp on an unlatched zone refused");
    t = b;
    t.zone[2].state = 3;
    t.zone[2].meaning = 1;
    TEST_CHECK(!tc_suspect_blob_validate(&t, sizeof(t)), "state 3 refused");
    t = b;
    t.zone[2].pad[1] = 1;
    TEST_CHECK(!tc_suspect_blob_validate(&t, sizeof(t)), "nonzero pad refused");
    t = b;
    t.reserved[0] = 1;
    TEST_CHECK(!tc_suspect_blob_validate(&t, sizeof(t)), "nonzero reserved refused");
}

static void test_tss_set_persist_block(void)
{
    TEST_SECTION("tc suspect: run-end note -> flush persists once -> blocks -> survives a reboot");
    tss_mount_fresh();
    TEST_CHECK(tc_suspect_store_start() == ESP_OK && tss_report(kStamp) == ESP_OK, "boot");
    char msg[200] = "";
    TEST_CHECK(!tc_suspect_start_refusal(0x07u, msg, sizeof(msg)), "nothing latched: no refusal");
    tc_suspect_note_run_end(0x04, 0x01); /* zone 3 blocks, zone 1 warns */
    TEST_CHECK(s_tss_writes == 0, "the executor-side note writes nothing (RAM only)");
    TEST_CHECK(tc_suspect_get(2) == TC_SUSPECT_BLOCK && tc_suspect_get(0) == TC_SUSPECT_WARN && tc_suspect_get(1) == TC_SUSPECT_NONE,
               "the pending note already counts");
    TEST_CHECK(tc_suspect_start_refusal(0x07u, msg, sizeof(msg)) && strstr(msg, "zone 3 thermocouple") != NULL && strstr(msg, "/settings/zones") != NULL,
               "the pending BLOCK refuses a start and names zone 3");
    TEST_CHECK(tc_suspect_dirty(), "dirty until flushed");
    TEST_CHECK(tc_suspect_flush() == ESP_OK && s_tss_writes == 1 && !tc_suspect_dirty(), "the flush writes once");
    TEST_CHECK(tc_suspect_flush() == ESP_OK && s_tss_writes == 1, "a second flush writes nothing");
    tss_reboot(kStamp);
    TEST_CHECK(tc_suspect_get(2) == TC_SUSPECT_BLOCK && tc_suspect_get(0) == TC_SUSPECT_WARN, "both states survive a reboot");
    TEST_CHECK(tc_suspect_start_refusal(0x07u, msg, sizeof(msg)) && strstr(msg, "zone 3") != NULL, "still blocks after the reboot");
    /* a warn alone never blocks */
    TEST_CHECK(tc_suspect_clear(2) == ESP_OK && !tc_suspect_start_refusal(0x07u, msg, sizeof(msg)), "only a WARN left: no refusal");
    /* a WARN never downgrades a BLOCK */
    tc_suspect_note_run_end(0x01, 0x00);
    TEST_CHECK(tc_suspect_flush() == ESP_OK && tc_suspect_get(0) == TC_SUSPECT_BLOCK, "a later BLOCK upgrades a WARN");
    tc_suspect_note_run_end(0x00, 0x01);
    TEST_CHECK(tc_suspect_flush() == ESP_OK && tc_suspect_get(0) == TC_SUSPECT_BLOCK, "a later WARN never downgrades a BLOCK");
    tss_unmount();
}

static void test_tss_clear_a(void)
{
    TEST_SECTION("tc suspect: (a) repaired / checked OK clears the latch and persists");
    tss_mount_fresh();
    TEST_CHECK(tc_suspect_store_start() == ESP_OK && tss_report(kStamp) == ESP_OK, "boot");
    tc_suspect_note_run_end(0x03, 0x00);
    TEST_CHECK(tc_suspect_flush() == ESP_OK, "latched zones 1 and 2");
    char msg[200] = "";
    TEST_CHECK(tc_suspect_clear(0) == ESP_OK && tc_suspect_get(0) == TC_SUSPECT_NONE && tc_suspect_get(1) == TC_SUSPECT_BLOCK,
               "zone 1 cleared, zone 2 untouched");
    TEST_CHECK(tc_suspect_start_refusal(0x07u, msg, sizeof(msg)) && strstr(msg, "zone 2") != NULL, "the start is still blocked, now by zone 2");
    TEST_CHECK(tc_suspect_clear(1) == ESP_OK && !tc_suspect_start_refusal(0x07u, msg, sizeof(msg)), "the last latch cleared: the start is allowed");
    int w = s_tss_writes;
    TEST_CHECK(tc_suspect_clear(1) == ESP_OK && s_tss_writes == w, "clearing a clear zone writes nothing");
    TEST_CHECK(tc_suspect_clear(3) == ESP_ERR_INVALID_ARG, "a bad zone is refused");
    tss_reboot(kStamp);
    TEST_CHECK(tc_suspect_get(0) == TC_SUSPECT_NONE && tc_suspect_get(1) == TC_SUSPECT_NONE, "the clears reached the file");
    /* a pending (not yet flushed) note is cleared too */
    tc_suspect_note_run_end(0x04, 0x00);
    TEST_CHECK(tc_suspect_clear(2) == ESP_OK && tc_suspect_get(2) == TC_SUSPECT_NONE, "a pending BLOCK is cleared before it was ever flushed");
    TEST_CHECK(tc_suspect_flush() == ESP_OK && tc_suspect_get(2) == TC_SUSPECT_NONE, "and the flush does not bring it back");
    tss_unmount();
}

static void test_tss_clear_b_thermocouple_changed(void)
{
    TEST_SECTION("tc suspect: (b) a changed or disabled thermocouple clears its latch (the zones-config hook), only that zone's");
    tss_mount_fresh();
    TEST_CHECK(tc_suspect_store_start() == ESP_OK && tss_report(kStamp) == ESP_OK, "boot");
    tc_suspect_note_run_end(0x07, 0x00);
    TEST_CHECK(tc_suspect_flush() == ESP_OK, "all three latched");
    const int w = s_tss_writes;
    uint32_t moved[3] = { kStamp[0], kStamp[1] + 1u, kStamp[2] }; /* zone 2's thermocouple assignment / cal changed */
    TEST_CHECK(tss_report(moved) == ESP_OK, "hook");
    TEST_CHECK(tc_suspect_get(1) == TC_SUSPECT_NONE && tc_suspect_get(0) == TC_SUSPECT_BLOCK && tc_suspect_get(2) == TC_SUSPECT_BLOCK,
               "only zone 2's latch is cleared");
    TEST_CHECK(tc_suspect_dirty(), "the hook is RAM only: the clear waits for the flush");
    TEST_CHECK(s_tss_writes == w, "no write from the hook");
    TEST_CHECK(tc_suspect_flush() == ESP_OK && s_tss_writes == w + 1, "the flush persists it once");
    tss_reboot(moved);
    TEST_CHECK(tc_suspect_get(1) == TC_SUSPECT_NONE && tc_suspect_get(0) == TC_SUSPECT_BLOCK, "persisted");
    /* a change made while the board was off: boot order start -> hook -> flush */
    uint32_t moved2[3] = { kStamp[0] + 5u, moved[1], moved[2] };
    tc_suspect_reset_for_test();
    TEST_CHECK(tc_suspect_store_start() == ESP_OK && tss_report(moved2) == ESP_OK && tc_suspect_get(0) == TC_SUSPECT_NONE,
               "a zone changed while off is cleared at boot");
    /* before the stamps are reported, a latch whose live stamp differs is never served */
    tc_suspect_reset_for_test();
    TEST_CHECK(tc_suspect_store_start() == ESP_OK, "restart");
    memcpy(s_live, moved2, sizeof(s_live));
    TEST_CHECK(tc_suspect_get(2) == TC_SUSPECT_BLOCK, "a matching live stamp serves the latch");
    s_live[2] ^= 0x10u;
    TEST_CHECK(tc_suspect_get(2) == TC_SUSPECT_NONE, "an unsaved live change of the thermocouple stops it blocking at once");
    tss_unmount();
}

static void test_tss_power_loss_mid_write(void)
{
    TEST_SECTION("tc suspect: power loss mid-write is atomic (the old file survives; RAM keeps the latch and retries)");
    tss_mount_fresh();
    TEST_CHECK(tc_suspect_store_start() == ESP_OK && tss_report(kStamp) == ESP_OK, "boot");
    tc_suspect_note_run_end(0x01, 0x00);
    TEST_CHECK(tc_suspect_flush() == ESP_OK, "zone 1 latched and saved");
    tc_suspect_note_run_end(0x02, 0x00);
    s_tss_fail_after_n = true; /* the write dies */
    TEST_CHECK(tc_suspect_flush() != ESP_OK && tc_suspect_dirty(), "a failed write is reported and stays dirty");
    char msg[200] = "";
    TEST_CHECK(tc_suspect_start_refusal(0x07u, msg, sizeof(msg)) && tc_suspect_get(1) == TC_SUSPECT_BLOCK, "RAM still blocks zone 2 for this boot");
    /* power cut: reboot reads whatever is on flash */
    tss_reboot(kStamp);
    TEST_CHECK(tc_suspect_get(0) == TC_SUSPECT_BLOCK && tc_suspect_get(1) == TC_SUSPECT_NONE, "after the power loss the previous file is intact: zone 1 only");
    /* a torn/garbage file is treated as empty and overwritten by the next write (item 7) */
    cfg_fs_deinit();
    TEST_CHECK(cfg_fs_init(TSS_SCRATCH_BASE, NULL) == ESP_OK, "remount");
    uint8_t junk[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    TEST_CHECK(cfg_fs_write_atomic(TC_SUSPECT_FILE_PATH, junk, sizeof(junk)) == ESP_OK, "setup: unusable file");
    tc_suspect_reset_for_test();
    TEST_CHECK(tc_suspect_store_start() == ESP_OK && tc_suspect_can_persist() && tc_suspect_get(0) == TC_SUSPECT_NONE,
               "a bad file is logged and treated as empty (the latch must not stay disabled forever)");
    s_tss_fail_after_n = false;
    (void)tss_report(kStamp);
    uint8_t buf[64];
    size_t len = 0;
    int w0 = s_tss_writes;
    TEST_CHECK(tc_suspect_flush() == ESP_OK && s_tss_writes == w0, "WP8b M-b: load and flush alone never touch the unusable file");
    TEST_CHECK(cfg_fs_read(TC_SUSPECT_FILE_PATH, buf, sizeof(buf), &len) == ESP_OK && len == sizeof(junk) && memcmp(buf, junk, sizeof(junk)) == 0,
               "the unusable file is still the junk");
    tc_suspect_note_run_end(0x04, 0x00);
    TEST_CHECK(tc_suspect_flush() == ESP_OK, "an explicit write (a run-end mark) replaces it");
    TEST_CHECK(cfg_fs_read(TC_SUSPECT_BAD_FILE_PATH, buf, sizeof(buf), &len) == ESP_OK && len == sizeof(junk) && memcmp(buf, junk, sizeof(junk)) == 0,
               "after one copy to tc_suspect.bad");
    TEST_CHECK(cfg_fs_read(TC_SUSPECT_FILE_PATH, buf, sizeof(buf), &len) == ESP_OK && len == 4 + sizeof(tc_suspect_blob_t) &&
                   tc_suspect_blob_validate(buf + 4, sizeof(tc_suspect_blob_t)),
               "the bad file is overwritten by a valid one");
    tc_suspect_note_run_end(0x01, 0x00);
    TEST_CHECK(tc_suspect_flush() == ESP_OK, "and a latch persists over it");
    tss_reboot(kStamp);
    TEST_CHECK(tc_suspect_get(0) == TC_SUSPECT_BLOCK, "the latch survives the reboot");
    tss_unmount();
}

static void test_tss_fail_open_and_unknown_stamp(void)
{
    TEST_SECTION("tc suspect: fail open when unread; a zone with an unknown stamp never blocks");
    tss_mount_fresh();
    char msg[200] = "";
    TEST_CHECK(!tc_suspect_start_refusal(0x07u, msg, sizeof(msg)) && tc_suspect_get(0) == TC_SUSPECT_NONE, "never started: nothing blocks");
    TEST_CHECK(tc_suspect_store_start() == ESP_OK, "start");
    tc_suspect_note_run_end(0x01, 0x00);
    /* no live stamp known: the pending mark counts for the block gate, but the flush cannot stamp it, so it stays pending */
    TEST_CHECK(tc_suspect_flush() == ESP_OK && s_tss_writes == 0 && tc_suspect_get(0) == TC_SUSPECT_BLOCK, "unstamped: kept pending, nothing written");
    (void)tss_report(kStamp);
    TEST_CHECK(tc_suspect_flush() == ESP_OK && s_tss_writes == 1, "once the stamp is known the flush persists it");
    tss_unmount();
    /* cfg_fs unmounted: the executor note still blocks this boot; the flush retries later */
    cfg_fs_deinit();
    tc_suspect_reset_for_test();
    TEST_CHECK(tc_suspect_store_start() == ESP_ERR_INVALID_STATE && !tc_suspect_ready(), "unmounted cfg_fs: unstarted");
    tc_suspect_note_run_end(0x01, 0x00);
    TEST_CHECK(tc_suspect_start_refusal(0x07u, msg, sizeof(msg)), "the note blocks this boot even before the file can be read");
    tc_suspect_reset_for_test();
}

static void test_tss_backup_and_reset(void)
{
    TEST_SECTION("tc suspect: backup snapshot/import (stamp must match the restored zone), factory erase");
    tss_mount_fresh();
    TEST_CHECK(tc_suspect_store_start() == ESP_OK && tss_report(kStamp) == ESP_OK, "boot");
    tc_suspect_note_run_end(0x02, 0x01);
    TEST_CHECK(tc_suspect_flush() == ESP_OK, "latched");
    uint8_t st[3];
    uint32_t m[3];
    TEST_CHECK(tc_suspect_snapshot(st, m) == 3 && st[0] == TC_SUSPECT_WARN && st[1] == TC_SUSPECT_BLOCK && st[2] == 0 && m[1] == kStamp[1] && m[2] == 0u,
               "export reports state and stamp");
    /* restore onto a fresh board whose zones have the same stamps */
    tss_mount_fresh();
    TEST_CHECK(tc_suspect_store_start() == ESP_OK && tss_report(kStamp) == ESP_OK, "fresh board");
    uint32_t cleared = 99;
    TEST_CHECK(tc_suspect_import(st, m, &cleared) == ESP_OK && cleared == 0u && s_tss_writes == 1, "import: one write");
    TEST_CHECK(tc_suspect_get(1) == TC_SUSPECT_BLOCK && tc_suspect_get(0) == TC_SUSPECT_WARN, "the latches came back");
    tss_reboot(kStamp);
    TEST_CHECK(tc_suspect_get(1) == TC_SUSPECT_BLOCK, "and survive a reboot");
    /* different thermocouple on restore: cleared, not an error */
    uint32_t other[3] = { kStamp[0], kStamp[1] + 1u, kStamp[2] };
    (void)tss_report(other);
    TEST_CHECK(tc_suspect_import(st, m, &cleared) == ESP_OK && (cleared & 0x2u) && tc_suspect_get(1) == TC_SUSPECT_NONE,
               "a backup stamp that does not match the restored zone is cleared");
    TEST_CHECK(tc_suspect_import(st, NULL, &cleared) == ESP_OK && tc_suspect_get(0) == TC_SUSPECT_WARN,
               "P1: an old backup (no stamp) never weakens a current latch: zone 0 WARN stays");
    {
        const uint8_t none3[3] = { 0, 0, 0 };
        (void)tss_report(kStamp);
        tc_suspect_note_run_end(0x02, 0x00);
        TEST_CHECK(tc_suspect_flush() == ESP_OK && tc_suspect_get(1) == TC_SUSPECT_BLOCK, "setup: a current BLOCK on zone 1");
        TEST_CHECK(tc_suspect_import(none3, NULL, &cleared) == ESP_OK && tc_suspect_get(1) == TC_SUSPECT_BLOCK,
                   "P1: a backup with NONE never replaces a current BLOCK");
        uint8_t warn3[3] = { 0, TC_SUSPECT_WARN, 0 };
        uint32_t wm3[3] = { 0u, kStamp[1], 0u };
        tc_suspect_note_run_end(0x02, 0x00);
        TEST_CHECK(tc_suspect_import(warn3, wm3, &cleared) == ESP_OK && tc_suspect_get(1) == TC_SUSPECT_BLOCK,
                   "P1: a weaker WARN never replaces a BLOCK (stored or pending)");
        /* unknown stamp: that zone is skipped, the others still import (LOW-4) */
        uint8_t two[3] = { TC_SUSPECT_WARN, 0, 0 };
        uint32_t tm[3] = { kStamp[0], 0u, 0u };
        s_live[0] = 0u; /* zone 0 stamp unknown */
        TEST_CHECK(tc_suspect_import(two, tm, &cleared) == ESP_OK && (cleared & 0x1u), "LOW-4: an unknown stamp skips that zone, not an error");
        s_live[0] = kStamp[0];
    }
    const uint8_t bad[3] = { 0, 3, 0 };
    TEST_CHECK(tc_suspect_import(bad, m, NULL) == ESP_ERR_INVALID_ARG, "a bad state refuses the whole import");
    /* factory erase under the save lock */
    (void)tss_report(kStamp);
    tc_suspect_note_run_end(0x01, 0x00);
    TEST_CHECK(tc_suspect_flush() == ESP_OK, "latched again");
    TEST_CHECK(tc_suspect_erase_for_reset() == ESP_OK, "erase");
    uint8_t buf[64];
    size_t len = 0;
    TEST_CHECK(cfg_fs_read(TC_SUSPECT_FILE_PATH, buf, sizeof(buf), &len) == ESP_ERR_NOT_FOUND && tc_suspect_get(0) == TC_SUSPECT_NONE, "file gone, RAM cleared");
    int w = s_tss_writes;
    TEST_CHECK(tc_suspect_flush() == ESP_OK && s_tss_writes == w, "a following flush does not recreate it");
    tss_unmount();
}

/* Decision 70 review fixes: disabled zone, consider mask, pending stamp, pending re-check, erase restart. */
static void test_tss_review_fixes(void)
{
    TEST_SECTION("tc suspect: consider mask, disabled zone clears, pending stamp, pending re-check, erase restart");
    char msg[200] = "";
    tss_mount_fresh();
    TEST_CHECK(tc_suspect_store_start() == ESP_OK && tss_report(kStamp) == ESP_OK, "boot");
    tc_suspect_note_run_end(0x04, 0x00);
    TEST_CHECK(tc_suspect_flush() == ESP_OK && tc_suspect_get(2) == TC_SUSPECT_BLOCK, "zone 3 latched");
    TEST_CHECK(!tc_suspect_start_refusal(0x03u, msg, sizeof(msg)), "a profile that fires zones 1-2 only is not blocked by zone 3");
    TEST_CHECK(!tc_suspect_start_refusal(0x00u, msg, sizeof(msg)), "no usable zone: never blocks");
    TEST_CHECK(tc_suspect_start_refusal(0x04u, msg, sizeof(msg)) && strstr(msg, "zone 3") != NULL, "the zone the profile fires blocks");
    /* disabling the zone (thermo_count lowered) clears the latch */
    int w = s_tss_writes;
    TEST_CHECK(tc_suspect_zones_changed(kStamp, 3, 0x04) == ESP_OK && tc_suspect_get(2) == TC_SUSPECT_NONE, "disabling the zone clears its latch");
    TEST_CHECK(tc_suspect_flush() == ESP_OK && s_tss_writes == w + 1, "the clear is persisted by the flush");
    tss_reboot(kStamp);
    TEST_CHECK(tc_suspect_get(2) == TC_SUSPECT_NONE, "and stays cleared after the reboot");
    /* a latch loaded from the file for a zone that is disabled at boot is cleared when the config is reported */
    tc_suspect_note_run_end(0x04, 0x00);
    TEST_CHECK(tc_suspect_flush() == ESP_OK, "latch zone 3 again");
    tc_suspect_reset_for_test();
    (void)tc_suspect_store_start();
    TEST_CHECK(tc_suspect_zones_changed(kStamp, 3, 0x04) == ESP_OK && tc_suspect_get(2) == TC_SUSPECT_NONE, "boot with the zone disabled: the file's latch is cleared");
    /* a pending mark noted for a zone that then gets disabled never applies */
    tss_reboot(kStamp);
    tc_suspect_note_run_end(0x02, 0x00);
    TEST_CHECK(tc_suspect_zones_changed(kStamp, 3, 0x02) == ESP_OK && tc_suspect_get(1) == TC_SUSPECT_NONE, "a pending mark of a disabled zone is dropped");
    TEST_CHECK(tc_suspect_flush() == ESP_OK && tc_suspect_get(1) == TC_SUSPECT_NONE, "and the flush does not apply it");
    (void)tss_report(kStamp);
    /* item 6: the pending mark carries the stamp it was noted under */
    tc_suspect_note_run_end(0x01, 0x00);
    const uint32_t moved[3] = { 0x9999u, 0x2222u, 0x3333u };
    TEST_CHECK(tss_report(moved) == ESP_OK && tc_suspect_get(0) == TC_SUSPECT_NONE, "a thermocouple change voids a pending mark noted under the old stamp");
    w = s_tss_writes;
    TEST_CHECK(tc_suspect_flush() == ESP_OK && tc_suspect_get(0) == TC_SUSPECT_NONE, "the flush does not stamp it with the new thermocouple");
    (void)w;
    /* the live stamp moved between the note and the flush with no report in between: the flush still must not stamp the old mark */
    tc_suspect_note_run_end(0x02, 0x00);
    s_live[1] ^= 0x55u;
    TEST_CHECK(tc_suspect_flush() == ESP_OK && tc_suspect_get(1) == TC_SUSPECT_NONE, "the flush drops a mark whose stamp no longer matches the live one");
    s_live[1] ^= 0x55u;
    tc_suspect_note_run_end(0x01, 0x00);
    TEST_CHECK(tc_suspect_get(0) == TC_SUSPECT_BLOCK, "a mark noted under the new stamp applies");
    TEST_CHECK(tc_suspect_flush() == ESP_OK && tc_suspect_get(0) == TC_SUSPECT_BLOCK, "and persists");
    TEST_CHECK(tc_suspect_clear(0) == ESP_OK, "clear");
    /* item 9: the RAM pending re-check */
    TEST_CHECK(!tc_suspect_pending_block(0x07u, msg, sizeof(msg)), "nothing pending");
    tc_suspect_note_run_end(0x02, 0x00);
    TEST_CHECK(tc_suspect_pending_block(0x02u, msg, sizeof(msg)) && strstr(msg, "zone 2") != NULL, "a pending block is seen without a stamp lookup");
    TEST_CHECK(!tc_suspect_pending_block(0x05u, msg, sizeof(msg)), "only for the zones the start considers");
    tc_suspect_note_run_end(0x00, 0x04);
    TEST_CHECK(!tc_suspect_pending_block(0x04u, msg, sizeof(msg)), "a warn is never a block");
    /* item 7: the erase makes the store restart (a bad-file flag and the started flag do not outlive it) */
    TEST_CHECK(tc_suspect_erase_for_reset() == ESP_OK && !tc_suspect_ready(), "the factory erase leaves the store unstarted");
    TEST_CHECK(tc_suspect_flush() == ESP_OK && tc_suspect_ready() && !tc_suspect_pending_block(0x07u, msg, sizeof(msg)), "and the next flush restarts it, nothing pending");
    tss_unmount();
}

void run_test_tc_suspect_store(void)
{
    test_tss_validator();
    test_tss_set_persist_block();
    test_tss_clear_a();
    test_tss_clear_b_thermocouple_changed();
    test_tss_power_loss_mid_write();
    test_tss_fail_open_and_unknown_stamp();
    test_tss_backup_and_reset();
    test_tss_review_fixes();
}
