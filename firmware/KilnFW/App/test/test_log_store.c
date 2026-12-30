// Host tests for log_store.c -- the rotating, capped on-flash store for
// firing/autotune logs (2026-09-01, "logs kept in external flash" gap).
//
// log_store.c is pure stdio (fopen/fread/fwrite/remove) with no ESP-IDF/
// FreeRTOS dependency at all, so these tests run it against a REAL temp
// directory on disk -- no filesystem stub needed (see log_store.h's own
// file banner for why: SPIFFS is mounted at a VFS path on-device, and
// standard C stdio already works transparently against any mounted VFS
// path, so this is exactly the code that runs on-device against "/logs").
//
// Its own executable (own $sources entry in build_host_tests.ps1, run via
// run_test_log_store() from test_main.c) -- no #include-the-.c-directly
// seam issue here, so it could have joined the main executable, but a
// filesystem-touching test gets its own working directory for the same
// isolation reason test_kiln_cfg_store.c/test_safety_cfg_store.c already
// use their own NVS stub instances.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define TLS_MKDIR(p) _mkdir(p)
#define TLS_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define TLS_MKDIR(p) mkdir((p), 0755)
#define TLS_RMDIR(p) rmdir(p)
#endif

#include "test_common.h"

#include "../drivers/persist/log_store.h"

/* Duplicates log_store.c's own private path-building convention on purpose:
 * these tests need to manufacture on-disk fixture state (pre-filled
 * segments, a blocked "directory where a file should be") that log_store's
 * public API has no way to set up directly, and to verify individual
 * segment files are actually gone after a rotation -- both require knowing
 * the exact on-disk layout, not just the API surface. */
static const char *kind_prefix(log_store_kind_t kind)
{
    return (kind == LOG_STORE_KIND_AUTOTUNE) ? "autotune" : "firing";
}

static void seg_path(const char *base, log_store_kind_t kind, size_t idx, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s_%010zu.log", base, kind_prefix(kind), idx);
}

static void manifest_path(const char *base, log_store_kind_t kind, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s.manifest", base, kind_prefix(kind));
}

static void write_manifest(const char *base, log_store_kind_t kind, size_t oldest, size_t newest)
{
    char path[600];
    manifest_path(base, kind, path, sizeof(path));
    FILE *f = fopen(path, "w");
    fprintf(f, "%zu %zu 1\n", oldest, newest);
    fclose(f);
}

/* Fills a segment file with `size` bytes of harmless padding so its on-disk
 * size is exactly `size` -- used to manufacture "this segment is already
 * (near) full" fixture state without having to actually call
 * log_store_append() thousands of times to get there for real. */
static void fill_segment(const char *base, log_store_kind_t kind, size_t idx, size_t size)
{
    char path[600];
    seg_path(base, kind, idx, path, sizeof(path));
    FILE *f = fopen(path, "wb");
    static const char pad[64] = "0123456789012345678901234567890123456789012345678901234567890\n";
    /* Well-framed records (uint16 length prefix + payload) so the mount-time torn-tail check
     * sees a clean segment of exactly `size` bytes. */
    size_t written = 0;
    while (written < size) {
        size_t rem = size - written;
        size_t take = rem >= 66u ? 66u : rem;
        size_t left = rem - take;
        if (left == 1u || left == 2u) {
            take -= 3u;
        }
        size_t plen = take - 2u;
        uint8_t pre[2] = { (uint8_t)(plen & 0xFFu), (uint8_t)((plen >> 8) & 0xFFu) };
        fwrite(pre, 1, 2, f);
        fwrite(pad, 1, plen, f);
        written += take;
    }
    fclose(f);
}

static bool file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    fclose(f);
    return true;
}

static void rmdir_recursive_best_effort(const char *dir)
{
    /* Test-scratch cleanup only -- best effort, no assertion on failure. */
    (void)dir;
}

/* Wipes a test scratch directory back to empty BEFORE a case starts.
 * Necessary because these tests run against real files on real disk (the
 * whole point -- see this file's header comment) and this same directory
 * name is reused on every run of the host test binary: without this, a
 * PREVIOUS run's segment/manifest files stay on disk in append mode and
 * silently blend into the NEXT run's assertions -- exactly the kind of
 * false pass this repo's "PROVEN able to fail" rule exists to catch. Found
 * the hard way: the round-trip test read back 4 stale copies of its own 3
 * lines the first time this was skipped. */
static void reset_scratch_dir(const char *base, log_store_kind_t kind, size_t max_idx)
{
    char path[600];
    manifest_path(base, kind, path, sizeof(path));
    remove(path);
    for (int slot = 0; slot < 2; slot++) {
        snprintf(path, sizeof(path), "%s/%s.manifest.%c", base, kind_prefix(kind), slot == 0 ? 'a' : 'b');
        remove(path);
    }
    for (size_t i = 0; i <= max_idx; i++) {
        seg_path(base, kind, i, path, sizeof(path));
        remove(path);       /* in case it is a file */
        TLS_RMDIR(path);    /* in case a previous run left it as a blocking directory */
    }
    TLS_RMDIR(base);
    TLS_MKDIR(base);
}

// ---------------------------------------------------------------------
// 1. Rotation bounds the on-disk size: manufacture the store already AT
//    its cap (LOG_STORE_MAX_SEGMENTS full segments), then write ENOUGH
//    MORE to force a real rotation past the cap, and assert the oldest
//    segment is actually gone and the total stays bounded. A test that
//    only writes less than the cap would never exercise trim_to_cap() at
//    all -- this one forces it to run for real, against real files.
// ---------------------------------------------------------------------
static void test_rotation_bounds_size(void)
{
    TEST_SECTION("log_store: rotation bounds on-disk size");

    const char *base = "log_store_test_rotation";
    log_store_kind_t kind = LOG_STORE_KIND_FIRING;
    reset_scratch_dir(base, kind, LOG_STORE_MAX_SEGMENTS + 4);
    TEST_CHECK(log_store_init(base) == ESP_OK, "init succeeds");

    /* Manufacture: LOG_STORE_MAX_SEGMENTS segments already on disk
     * (indices 0..MAX-1), the last one already at the per-segment cap so
     * the very next append is forced to rotate to a brand-new segment
     * (index MAX), pushing the retained count to MAX+1 -- exactly the
     * condition trim_to_cap() exists to correct. */
    size_t last_idx = LOG_STORE_MAX_SEGMENTS - 1;
    for (size_t i = 0; i < LOG_STORE_MAX_SEGMENTS; i++) {
        fill_segment(base, kind, i, i == last_idx ? LOG_STORE_SEGMENT_MAX_BYTES : (size_t)256);
    }
    write_manifest(base, kind, 0, last_idx);

    /* Reload so log_store picks up the manufactured state instead of
     * whatever it inferred on the first init() above (which saw nothing). */
    TEST_CHECK(log_store_init(base) == ESP_OK, "re-init picks up manufactured state");
    TEST_CHECK(log_store_segment_count(kind) == LOG_STORE_MAX_SEGMENTS, "starts exactly at the cap");

    char oldest_path[600];
    seg_path(base, kind, 0, oldest_path, sizeof(oldest_path));
    TEST_CHECK(file_exists(oldest_path), "oldest segment (index 0) exists before the push");

    /* This append cannot fit in the already-full last segment -> rotates to
     * a new segment (index MAX_SEGMENTS) -> count becomes MAX_SEGMENTS+1 ->
     * trim_to_cap() must delete index 0 to bring it back to MAX_SEGMENTS. */
    static const char rec[] = "the record that forces rotation past the cap";
    TEST_CHECK(log_store_append(kind, rec, sizeof(rec)) == ESP_OK,
               "append that forces rotation succeeds");

    TEST_CHECK(log_store_segment_count(kind) <= LOG_STORE_MAX_SEGMENTS,
               "segment count never exceeds the cap after rotation");
    TEST_CHECK(!file_exists(oldest_path), "oldest segment was actually deleted, not just uncounted");
    TEST_CHECK(log_store_total_bytes(kind) <= LOG_STORE_MAX_TOTAL_BYTES,
               "total retained bytes stays under the hard cap");

    rmdir_recursive_best_effort(base);
}

// ---------------------------------------------------------------------
// 2. A full/failing filesystem degrades safely: it must never wedge or
//    crash the caller. Simulated by putting a DIRECTORY exactly where the
//    next segment file needs to be created -- fopen(path, "a") on a
//    directory path fails predictably on both Windows and POSIX, which is
//    a portable stand-in for "the filesystem refused this write" without
//    needing to actually fill a whole disk.
// ---------------------------------------------------------------------
static void test_full_filesystem_degrades_safely(void)
{
    TEST_SECTION("log_store: full/failing filesystem degrades safely");

    const char *base = "log_store_test_full";
    log_store_kind_t kind = LOG_STORE_KIND_AUTOTUNE;
    reset_scratch_dir(base, kind, 4);
    TEST_CHECK(log_store_init(base) == ESP_OK, "init succeeds");

    static const char before[] = "record before the obstruction";
    TEST_CHECK(log_store_append(kind, before, sizeof(before)) == ESP_OK,
               "a normal append succeeds first");

    /* Block the NEXT segment (index 1) with a directory of the same name,
     * then manufacture segment 0 as already full so the next append is
     * forced to try to create segment 1 -- and fail. */
    fill_segment(base, kind, 0, LOG_STORE_SEGMENT_MAX_BYTES);
    write_manifest(base, kind, 0, 0);
    TEST_CHECK(log_store_init(base) == ESP_OK, "re-init picks up the full segment 0");

    char blocked_path[600];
    seg_path(base, kind, 1, blocked_path, sizeof(blocked_path));
    TEST_CHECK(TLS_MKDIR(blocked_path) == 0, "test setup: directory created where segment 1 should be");

    /* This must NOT crash, hang, or assert -- it must simply report failure
     * and drop the line. Called several times in a row to prove it keeps
     * returning cleanly rather than wedging on the second call. */
    static const char blocked[] = "this record cannot be written -- segment 1 is blocked";
    for (int i = 0; i < 5; i++) {
        esp_err_t rc = log_store_append(kind, blocked, sizeof(blocked));
        TEST_CHECK(rc != ESP_OK, "append against a blocked segment reports failure, not success");
    }

    /* Recovery: once the obstruction is gone, the store must go on working
     * -- proving the earlier failures left no corrupted/stuck internal
     * state (the caller, telemetry_log.c, is never blocked or wedged by a
     * transient full-filesystem condition). */
    TEST_CHECK(TLS_RMDIR(blocked_path) == 0, "test cleanup: obstruction removed");
    static const char recovered[] = "recovered after the obstruction was cleared";
    TEST_CHECK(log_store_append(kind, recovered, sizeof(recovered)) == ESP_OK,
               "append succeeds again once the obstruction is gone -- no wedge");

    rmdir_recursive_best_effort(base);
}

// ---------------------------------------------------------------------
// 3. Round-trip: what is written comes back byte-for-byte in the same
//    order, using an ASYMMETRIC fixture (three distinct, different-length
//    lines with no repeated structure) so an index/ordering bug fails
//    loudly instead of accidentally passing the way three identical or
//    palindromic lines could.
// ---------------------------------------------------------------------
static void test_round_trip_asymmetric(void)
{
    TEST_SECTION("log_store: round-trip returns the same values in the same order");

    const char *base = "log_store_test_roundtrip";
    log_store_kind_t kind = LOG_STORE_KIND_AUTOTUNE;
    reset_scratch_dir(base, kind, 2);
    TEST_CHECK(log_store_init(base) == ESP_OK, "init succeeds");

    /* Deliberately includes embedded 0x00 and 0x0A bytes in `second` --
     * exactly the bytes a text-line store could never round-trip -- to
     * prove this binary, length-prefixed store genuinely does not treat
     * either as a delimiter. */
    static const uint8_t first[] = { 0xE7, 0x01, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00 };
    static const uint8_t second[] = { 0x00, 0x0A, 0xFF, 0x0A, 0x00 };
    static const uint8_t third[] = { 0xE7, 0x01, 0x02, 0x01, 0x99, 0x01, 0x02, 0x03,
                                      0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B };

    TEST_CHECK(log_store_append(kind, first, sizeof(first)) == ESP_OK, "append record 1");
    TEST_CHECK(log_store_append(kind, second, sizeof(second)) == ESP_OK, "append record 2");
    TEST_CHECK(log_store_append(kind, third, sizeof(third)) == ESP_OK, "append record 3");

    log_store_reader_t *rd = log_store_reader_open(kind);
    TEST_CHECK(rd != NULL, "reader opens");

    uint8_t out[LOG_STORE_MAX_RECORD_LEN];
    size_t out_len = 0;

    TEST_CHECK(log_store_reader_next(rd, out, sizeof(out), &out_len) && out_len == sizeof(first) &&
                   memcmp(out, first, sizeof(first)) == 0,
               "record 1 comes back first and unchanged, including its embedded zero byte");
    TEST_CHECK(log_store_reader_next(rd, out, sizeof(out), &out_len) && out_len == sizeof(second) &&
                   memcmp(out, second, sizeof(second)) == 0,
               "record 2 comes back second and unchanged, including its embedded 0x00/0x0A bytes");
    TEST_CHECK(log_store_reader_next(rd, out, sizeof(out), &out_len) && out_len == sizeof(third) &&
                   memcmp(out, third, sizeof(third)) == 0,
               "record 3 comes back third and unchanged");
    TEST_CHECK(!log_store_reader_next(rd, out, sizeof(out), &out_len), "reader reports end-of-stream after 3 records");

    log_store_reader_close(rd);
    rmdir_recursive_best_effort(base);
}

// REVIEW 2026-09-02. The length prefix comes off flash and can be anything
// after a single corrupted byte, but the reader's scratch buffer is only
// LOG_STORE_MAX_RECORD_LEN and the excess is fseek'd over, never buffered.
// log_store_reader_next() used to bound its memcpy (and *out_len) by that
// on-disk length rather than by how many bytes it actually read, so a caller
// passing a `cap` larger than LOG_STORE_MAX_RECORD_LEN got a copy of
// min(rec_len, cap) bytes out of a LOG_STORE_MAX_RECORD_LEN buffer -- an
// out-of-bounds stack read of up to ~64 KiB from one bad byte on flash.
// log_http.c happens to pass cap == LOG_STORE_MAX_RECORD_LEN, which masked
// it; that is a property of that caller, not of this function's contract.
static void test_corrupt_oversized_length_prefix_never_reports_more_than_it_read(void)
{
    TEST_SECTION("log_store: a corrupt oversized length prefix must never make the reader copy or report "
                 "more bytes than it actually read into its own buffer");

    const char *base = "log_store_test_corrupt";
    log_store_kind_t kind = LOG_STORE_KIND_FIRING;
    reset_scratch_dir(base, kind, 2);
    TEST_CHECK(log_store_init(base) == ESP_OK, "init succeeds");

    // Twelve records (12 * (2 + 8) = 120 bytes) so that after the patched
    // prefix there are still MORE than LOG_STORE_MAX_RECORD_LEN bytes left
    // in the file. That matters: with too few bytes behind it the reader's
    // short-read branch abandons the segment before it ever reaches the
    // copy, and the test would pass without exercising anything.
    static const uint8_t rec[] = { 0xE7, 0x01, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00 };
    for (int i = 0; i < 12; i++) {
        TEST_CHECK(log_store_append(kind, rec, sizeof(rec)) == ESP_OK, "append a good record");
    }

    // Corrupt ONLY the on-disk length prefix of that record: claim 5000
    // bytes where 8 were written. Everything else on disk is untouched.
    char path[600];
    seg_path(base, kind, 0, path, sizeof(path));
    FILE *f = fopen(path, "r+b");
    TEST_CHECK(f != NULL, "the segment file the append created can be reopened for patching");
    if (f) {
        uint8_t bad_prefix[2] = { (uint8_t)(5000u & 0xFFu), (uint8_t)((5000u >> 8) & 0xFFu) };
        TEST_CHECK(fwrite(bad_prefix, 1, sizeof(bad_prefix), f) == sizeof(bad_prefix), "prefix patched");
        fclose(f);
    }

    log_store_reader_t *rd = log_store_reader_open(kind);
    TEST_CHECK(rd != NULL, "reader opens on the corrupted segment");

    // A caller buffer far LARGER than LOG_STORE_MAX_RECORD_LEN -- the shape
    // that turns the unbounded copy into a real overread. Nothing may be
    // reported beyond what the reader's own scratch buffer can hold.
    static uint8_t big_out[8192];
    memset(big_out, 0xAB, sizeof(big_out));
    size_t out_len = (size_t)-1;
    bool got = log_store_reader_next(rd, big_out, sizeof(big_out), &out_len);
    TEST_CHECK(got, "the reader still returns a record for the corrupted prefix (there are plenty of bytes "
                    "behind it) -- this is the path where the copy actually happens");
    TEST_CHECK(out_len <= LOG_STORE_MAX_RECORD_LEN,
               "out_len must never exceed LOG_STORE_MAX_RECORD_LEN -- the reader cannot have read more than "
               "its own scratch buffer holds, whatever the on-disk prefix claims");

    log_store_reader_close(rd);
    rmdir_recursive_best_effort(base);
}

static bool file_exists_seg(const char *base, log_store_kind_t kind, size_t idx)
{
    char p[600];
    seg_path(base, kind, idx, p, sizeof(p));
    return file_exists(p);
}

static bool read_manifest_copy_for_test(const char *path, unsigned long *o, unsigned long *n, int *h, unsigned long *q)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    char term = 0;
    int got = fscanf(f, "%lu %lu %d %lu %c", o, n, h, q, &term);
    fclose(f);
    return got == 5 && term == '#';
}

static void write_raw(const char *path, const void *data, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(data, 1, n, f);
        fclose(f);
    }
}

// ---------------------------------------------------------------------
// AUDIT_LOGSTORE_TIME LOW-4: a manifest copy torn by a power cut must not
// orphan the segments; the other copy still describes the store.
// ---------------------------------------------------------------------
static void test_torn_manifest_recovers_from_other_copy(void)
{
    TEST_SECTION("log_store: torn/empty manifest copy falls back to the other copy (LOW-4)");
    const char *base = "log_store_test_manifest";
    log_store_kind_t kind = LOG_STORE_KIND_FIRING;
    reset_scratch_dir(base, kind, 12);
    TEST_CHECK(log_store_init(base) == ESP_OK, "init");
    static const char rec[] = "rec";
    for (int i = 0; i < 3; i++) {
        TEST_CHECK(log_store_append(kind, rec, sizeof(rec)) == ESP_OK, "append");
    }
    fill_segment(base, kind, 0, LOG_STORE_SEGMENT_MAX_BYTES);
    TEST_CHECK(log_store_append(kind, rec, sizeof(rec)) == ESP_OK, "append rolls to segment 1");
    TEST_CHECK(log_store_append(kind, rec, sizeof(rec)) == ESP_OK, "append to segment 1");
    TEST_CHECK(log_store_segment_count(kind) == 2, "two segments before the 'power cut'");

    /* Truncate the copy that was written LAST (the one a cut mid-write would have emptied). */
    char pa[600], pb[600];
    snprintf(pa, sizeof(pa), "%s/firing.manifest.a", base);
    snprintf(pb, sizeof(pb), "%s/firing.manifest.b", base);
    unsigned long oa, na, qa, ob, nb, qb;
    int ha, hb;
    bool va = read_manifest_copy_for_test(pa, &oa, &na, &ha, &qa);
    bool vb = read_manifest_copy_for_test(pb, &ob, &nb, &hb, &qb);
    TEST_CHECK(va && vb, "both manifest copies exist and are complete");
    write_raw((va && vb && qa > qb) ? pa : pb, "", 0);
    TEST_CHECK(log_store_init(base) == ESP_OK, "re-init after the torn write");
    TEST_CHECK(log_store_segment_count(kind) >= 2, "old segments are still tracked, not restarted at idx 0");
    TEST_CHECK(file_exists_seg(base, kind, 0), "segment 0 still on disk");

    /* A half-written copy (no '#' terminator) is also rejected. */
    write_raw(pa, "0 1 1 99", 8);
    write_raw(pb, "", 0);
    TEST_CHECK(log_store_init(base) == ESP_OK, "re-init with both copies damaged");
    TEST_CHECK(log_store_segment_count(kind) == 0, "an unterminated (half-written) copy is not trusted");
}

// With both copies complete, the higher sequence number wins in either slot.
static void test_manifest_highest_sequence_wins(void)
{
    TEST_SECTION("log_store: both manifest copies valid -- the higher sequence wins (LOW-4)");
    const char *base = "log_store_test_manifest_seq";
    log_store_kind_t kind = LOG_STORE_KIND_FIRING;
    reset_scratch_dir(base, kind, 13);
    char pa[600], pb[600];
    snprintf(pa, sizeof(pa), "%s/firing.manifest.a", base);
    snprintf(pb, sizeof(pb), "%s/firing.manifest.b", base);
    write_raw(pa, "0 0 1 5 #\n", 10);
    write_raw(pb, "0 2 1 9 #\n", 10);
    TEST_CHECK(log_store_init(base) == ESP_OK, "init");
    TEST_CHECK(log_store_segment_count(kind) == 3, "copy b (seq 9) wins over copy a (seq 5)");
    write_raw(pa, "0 2 1 9 #\n", 10);
    write_raw(pb, "0 0 1 5 #\n", 10);
    TEST_CHECK(log_store_init(base) == ESP_OK, "re-init");
    TEST_CHECK(log_store_segment_count(kind) == 3, "copy a (seq 9) wins over copy b (seq 5)");
}

// ---------------------------------------------------------------------
// AUDIT_LOGSTORE_TIME LOW-5: a torn tail must never have records appended after it.
// ---------------------------------------------------------------------
static void test_torn_tail_starts_new_segment(void)
{
    TEST_SECTION("log_store: torn final record -> new appends start a fresh segment (LOW-5)");
    const char *base = "log_store_test_torn";
    log_store_kind_t kind = LOG_STORE_KIND_FIRING;
    reset_scratch_dir(base, kind, 4);
    TEST_CHECK(log_store_init(base) == ESP_OK, "init");
    static const char r1[] = "first-good-record";
    static const char r2[] = "second-good-record";
    TEST_CHECK(log_store_append(kind, r1, sizeof(r1)) == ESP_OK, "append 1");
    TEST_CHECK(log_store_append(kind, r2, sizeof(r2)) == ESP_OK, "append 2");

    /* Power cut mid-record: a length prefix promising 20 bytes, only 5 present. */
    char sp[600];
    seg_path(base, kind, 0, sp, sizeof(sp));
    FILE *f = fopen(sp, "ab");
    uint8_t torn[] = { 20, 0, 'a', 'b', 'c', 'd', 'e' };
    fwrite(torn, 1, sizeof(torn), f);
    fclose(f);

    TEST_CHECK(log_store_init(base) == ESP_OK, "re-init (reboot)");
    static const char r3[] = "after-reboot-record";
    TEST_CHECK(log_store_append(kind, r3, sizeof(r3)) == ESP_OK, "append after reboot");

    log_store_reader_t *rd = log_store_reader_open(kind);
    uint8_t buf[LOG_STORE_MAX_RECORD_LEN];
    size_t n = 0;
    int count = 0;
    bool got_r3 = false;
    while (log_store_reader_next(rd, buf, sizeof(buf), &n)) {
        count++;
        if (n == sizeof(r3) && memcmp(buf, r3, sizeof(r3)) == 0) {
            got_r3 = true;
        }
    }
    log_store_reader_close(rd);
    TEST_CHECK(got_r3, "the post-reboot record is readable intact (not misaligned behind the torn tail)");
    TEST_CHECK(count == 3, "exactly the two good records and the new one are returned (torn tail dropped)");

    /* A clean store must NOT burn a segment per boot. */
    size_t segs = log_store_segment_count(kind);
    TEST_CHECK(log_store_init(base) == ESP_OK, "re-init again");
    TEST_CHECK(log_store_segment_count(kind) == segs, "a clean tail does not start a new segment");
}

// AUDIT5 LOW-6. A 00 00 length prefix (flash zero-fill) used to come back as a zero-length "record"; the HTTP
// stream turned that into a 0-byte chunk, which ends the response, dropping every later record silently.
static void test_zero_length_record_is_skipped_and_counted(void)
{
    TEST_SECTION("log_store: a zero-length record is skipped and counted; the records after it stay readable (AUDIT5 LOW-6)");
    const char *base = "log_store_test_zero";
    log_store_kind_t kind = LOG_STORE_KIND_FIRING;
    reset_scratch_dir(base, kind, 4);
    TEST_CHECK(log_store_init(base) == ESP_OK, "init");
    /* [len 3 "abc"][00 00][00 00][len 3 "def"] written by hand (the API never writes a zero prefix). */
    static const uint8_t seg[] = { 3, 0, 'a', 'b', 'c', 0, 0, 0, 0, 3, 0, 'd', 'e', 'f' };
    char sp[600];
    seg_path(base, kind, 0, sp, sizeof(sp));
    write_raw(sp, seg, sizeof(seg));
    write_manifest(base, kind, 0, 0);
    TEST_CHECK(log_store_init(base) == ESP_OK, "re-init picks the hand-made segment up");

    log_store_reader_t *rd = log_store_reader_open(kind);
    uint8_t buf[LOG_STORE_MAX_RECORD_LEN];
    size_t n = 0;
    int count = 0;
    bool got_def = false, any_zero = false;
    while (log_store_reader_next(rd, buf, sizeof(buf), &n)) {
        count++;
        if (n == 0) any_zero = true;
        if (n == 3 && memcmp(buf, "def", 3) == 0) got_def = true;
    }
    TEST_CHECK(!any_zero, "no zero-length record is ever handed to the caller");
    TEST_CHECK(count == 2 && got_def, "abc and the record AFTER the zero prefixes are both returned");
    TEST_CHECK(log_store_reader_skipped(rd) == 2, "both zero prefixes are counted so the download can mark them");
    log_store_reader_close(rd);
    rmdir_recursive_best_effort(base);
}

// AUDIT5 LOW-6: the ring wraps (oldest segment deleted by a rotation) while a reader is part-way through it.
static void test_wrap_around_with_reader_in_the_middle(void)
{
    TEST_SECTION("log_store: rotation deletes the oldest segment while a reader is inside it (AUDIT5 LOW-6)");
    const char *base = "log_store_test_wrapread";
    log_store_kind_t kind = LOG_STORE_KIND_FIRING;
    reset_scratch_dir(base, kind, LOG_STORE_MAX_SEGMENTS + 4);
    TEST_CHECK(log_store_init(base) == ESP_OK, "init");
    size_t last_idx = LOG_STORE_MAX_SEGMENTS - 1;
    for (size_t i = 0; i < LOG_STORE_MAX_SEGMENTS; i++) {
        fill_segment(base, kind, i, i == last_idx ? LOG_STORE_SEGMENT_MAX_BYTES : (size_t)4096);
    }
    write_manifest(base, kind, 0, last_idx);
    TEST_CHECK(log_store_init(base) == ESP_OK, "re-init picks the full store up");

    log_store_reader_t *rd = log_store_reader_open(kind);
    uint8_t buf[LOG_STORE_MAX_RECORD_LEN];
    size_t n = 0;
    size_t count = 0;
    for (int i = 0; i < 5; i++) {
        TEST_CHECK(log_store_reader_next(rd, buf, sizeof(buf), &n), "reader reads inside segment 0");
        count++;
    }
    /* The writer rotates now: segment 0 (the one the reader has open) is trimmed away. */
    static const char rec[] = "record that forces the wrap";
    TEST_CHECK(log_store_append(kind, rec, sizeof(rec)) == ESP_OK, "append forces rotation past the cap");

    size_t guard = 0;
    bool zero_seen = false;
    while (log_store_reader_next(rd, buf, sizeof(buf), &n) && guard++ < 100000) {
        count++;
        if (n == 0) zero_seen = true;
    }
    TEST_CHECK(guard < 100000, "the reader still reaches end of stream (does not wedge or loop)");
    TEST_CHECK(!zero_seen, "no empty record appears around the wrap");
    TEST_CHECK(count >= 5 + 100, "the records after the wrap point stay readable");
    log_store_reader_close(rd);
    rmdir_recursive_best_effort(base);
}

void run_test_log_store(void)
{
    test_zero_length_record_is_skipped_and_counted();
    test_wrap_around_with_reader_in_the_middle();
    test_torn_manifest_recovers_from_other_copy();
    test_manifest_highest_sequence_wins();
    test_torn_tail_starts_new_segment();
    test_rotation_bounds_size();
    test_full_filesystem_degrades_safely();
    test_round_trip_asymmetric();
    test_corrupt_oversized_length_prefix_never_reports_more_than_it_read();
}
