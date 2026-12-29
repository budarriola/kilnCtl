#include "log_store.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define LOG_STORE_MKDIR(path) _mkdir(path)
#else
#include <sys/stat.h>
#define LOG_STORE_MKDIR(path) mkdir((path), 0755)
#endif

/* No dirent.h anywhere in this file on purpose: the host test build is MSVC,
 * which has no dirent.h, and this module needs to compile identically on
 * host and on-device. Instead of scanning the directory, each kind's
 * [oldest_idx, newest_idx] segment range is tracked explicitly and persisted
 * to a tiny manifest file -- see this file's header comment in log_store.h
 * for the rotation policy this implements. */

typedef struct {
    bool          has_data;
    size_t        oldest_idx;
    size_t        newest_idx;
    unsigned long manifest_seq;  /* sequence of the last manifest copy written or loaded */
    int           manifest_slot; /* which copy (0 = ".manifest.a", 1 = ".manifest.b") the NEXT save writes */
    bool          legacy_removed;
} kind_state_t;

static char         s_base_dir[512];
static bool         s_init = false;
static kind_state_t s_state[LOG_STORE_KIND_COUNT];

static const char *kind_prefix(log_store_kind_t kind)
{
    return (kind == LOG_STORE_KIND_AUTOTUNE) ? "autotune" : "firing";
}

static void segment_path(log_store_kind_t kind, size_t idx, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s_%010zu.log", s_base_dir, kind_prefix(kind), idx);
}

static void manifest_path(log_store_kind_t kind, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s.manifest", s_base_dir, kind_prefix(kind));
}

/* AUDIT_LOGSTORE_TIME LOW-4: the manifest used to be one file rewritten with
 * fopen("w"), which truncates first; SPIFFS has no atomic replace, so a power
 * cut between the truncate and the write left an empty manifest and orphaned
 * every old segment. It is now TWO copies (".manifest.a" / ".manifest.b")
 * written alternately, each carrying a sequence number and a trailing '#'
 * that only a complete write contains. A torn write can only damage the copy
 * being written; the other still holds the previous state, and load picks the
 * valid copy with the higher sequence. The old single-file ".manifest" is
 * still read as a last-resort fallback so existing stores migrate. */
static void manifest_copy_path(log_store_kind_t kind, int slot, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s.manifest.%c", s_base_dir, kind_prefix(kind), slot == 0 ? 'a' : 'b');
}

static long file_size_or_zero(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 0;
    }
    long sz = ftell(f);
    fclose(f);
    return sz < 0 ? 0 : sz;
}

/* Reads one manifest copy. True only for a COMPLETE copy (all four fields and
 * the '#' terminator). */
static bool read_manifest_copy(const char *path, unsigned long *oldest, unsigned long *newest, int *has,
                               unsigned long *seq)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    char term = 0;
    int got = fscanf(f, "%lu %lu %d %lu %c", oldest, newest, has, seq, &term);
    fclose(f);
    return got == 5 && term == '#';
}

static void load_manifest(log_store_kind_t kind)
{
    kind_state_t *st = &s_state[kind];
    st->has_data = false;
    st->oldest_idx = 0;
    st->newest_idx = 0;
    st->manifest_seq = 0;
    st->manifest_slot = 0;
    st->legacy_removed = false;

    unsigned long o[2] = { 0, 0 }, n[2] = { 0, 0 }, q[2] = { 0, 0 };
    int h[2] = { 0, 0 };
    bool ok[2];
    for (int slot = 0; slot < 2; slot++) {
        char path[600];
        manifest_copy_path(kind, slot, path, sizeof(path));
        ok[slot] = read_manifest_copy(path, &o[slot], &n[slot], &h[slot], &q[slot]);
    }
    if (ok[0] || ok[1]) {
        int best = (ok[0] && ok[1]) ? ((q[1] > q[0]) ? 1 : 0) : (ok[0] ? 0 : 1);
        st->oldest_idx = (size_t)o[best];
        st->newest_idx = (size_t)n[best];
        st->has_data = (h[best] != 0);
        st->manifest_seq = q[best];
        st->manifest_slot = 1 - best; /* next save overwrites the OTHER (older or damaged) copy */
        return;
    }

    /* Neither new-format copy is usable: fall back to the legacy single file. */
    char path[600];
    manifest_path(kind, path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) {
        return;
    }
    unsigned long oldest = 0, newest = 0;
    int has = 0;
    if (fscanf(f, "%lu %lu %d", &oldest, &newest, &has) == 3) {
        st->oldest_idx = (size_t)oldest;
        st->newest_idx = (size_t)newest;
        st->has_data = (has != 0);
    }
    fclose(f);
}

static esp_err_t save_manifest(log_store_kind_t kind)
{
    kind_state_t *st = &s_state[kind];
    char path[600];
    manifest_copy_path(kind, st->manifest_slot, path, sizeof(path));
    FILE *f = fopen(path, "w");
    if (!f) {
        return ESP_FAIL;
    }
    unsigned long seq = st->manifest_seq + 1ul;
    int n = fprintf(f, "%zu %zu %d %lu #\n", st->oldest_idx, st->newest_idx, st->has_data ? 1 : 0, seq);
    int close_rc = fclose(f);
    if (n < 0 || close_rc != 0) {
        return ESP_FAIL;
    }
    st->manifest_seq = seq;
    st->manifest_slot = 1 - st->manifest_slot;
    if (!st->legacy_removed) {
        /* One-time: the legacy single file is stale now that a complete new copy exists. */
        char legacy[600];
        manifest_path(kind, legacy, sizeof(legacy));
        (void)remove(legacy);
        st->legacy_removed = true;
    }
    return ESP_OK;
}

/* AUDIT_LOGSTORE_TIME LOW-5: true when the newest segment does not end exactly
 * on a record boundary (power cut after the length prefix or partway through a
 * payload). Appending after such a tail would misalign every later record. */
static bool newest_segment_tail_is_torn(log_store_kind_t kind)
{
    kind_state_t *st = &s_state[kind];
    char path[600];
    segment_path(kind, st->newest_idx, path, sizeof(path));
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false; /* no file: nothing to append after */
    }
    bool torn = false;
    for (;;) {
        uint8_t pre[2];
        size_t got = fread(pre, 1, sizeof(pre), f);
        if (got == 0) {
            break; /* clean EOF on a record boundary */
        }
        size_t len = (size_t)pre[0] | ((size_t)pre[1] << 8);
        if (got != sizeof(pre) || len == 0 || len > LOG_STORE_MAX_RECORD_LEN) {
            torn = true;
            break;
        }
        uint8_t buf[LOG_STORE_MAX_RECORD_LEN];
        if (fread(buf, 1, len, f) != len) {
            torn = true;
            break;
        }
    }
    fclose(f);
    return torn;
}

static void trim_to_cap(log_store_kind_t kind);

/* Mount-time repair of the persisted state against what is really on flash. */
static void reconcile_after_load(log_store_kind_t kind)
{
    kind_state_t *st = &s_state[kind];
    if (!st->has_data) {
        return;
    }
    bool changed = false;
    /* A rollover creates segment N+1 before the manifest records it; a power cut in
     * between leaves the manifest one behind. Adopt segments that exist past newest. */
    for (;;) {
        char path[600];
        segment_path(kind, st->newest_idx + 1, path, sizeof(path));
        FILE *f = fopen(path, "rb");
        if (!f) {
            break;
        }
        fclose(f);
        st->newest_idx++;
        changed = true;
    }
    if (newest_segment_tail_is_torn(kind)) {
        st->newest_idx++; /* new appends start a fresh segment; the torn one is kept readable */
        changed = true;
    }
    if (changed) {
        trim_to_cap(kind);
        (void)save_manifest(kind);
    }
}

esp_err_t log_store_init(const char *base_dir)
{
    if (!base_dir || base_dir[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (strlen(base_dir) >= sizeof(s_base_dir)) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Best-effort: if it already exists this fails harmlessly (EEXIST on
     * POSIX, similar on Windows) and is not treated as an error -- the
     * directory being there already is the success case, not a failure. */
    LOG_STORE_MKDIR(base_dir);

    strncpy(s_base_dir, base_dir, sizeof(s_base_dir) - 1);
    s_base_dir[sizeof(s_base_dir) - 1] = '\0';
    s_init = true;

    for (int k = 0; k < LOG_STORE_KIND_COUNT; k++) {
        load_manifest((log_store_kind_t)k);
        reconcile_after_load((log_store_kind_t)k);
    }
    return ESP_OK;
}

bool log_store_is_init(void)
{
    return s_init;
}

static esp_err_t rotate_if_needed(log_store_kind_t kind, size_t record_len)
{
    kind_state_t *st = &s_state[kind];

    if (!st->has_data) {
        st->oldest_idx = 0;
        st->newest_idx = 0;
        st->has_data = true;
        return ESP_OK;
    }

    char path[600];
    segment_path(kind, st->newest_idx, path, sizeof(path));
    long cur_size = file_size_or_zero(path);
    size_t needed = (size_t)cur_size + 2u + record_len; /* +2 for the uint16 length prefix */

    if (cur_size > 0 && needed > LOG_STORE_SEGMENT_MAX_BYTES) {
        st->newest_idx++;
    }
    return ESP_OK;
}

static void trim_to_cap(log_store_kind_t kind)
{
    kind_state_t *st = &s_state[kind];
    if (!st->has_data) {
        return;
    }
    while ((st->newest_idx - st->oldest_idx + 1) > LOG_STORE_MAX_SEGMENTS) {
        char old_path[600];
        segment_path(kind, st->oldest_idx, old_path, sizeof(old_path));
        remove(old_path); /* best-effort -- an already-missing file is fine */
        st->oldest_idx++;
    }
}

esp_err_t log_store_append(log_store_kind_t kind, const void *data, size_t len)
{
    if (!s_init) {
        return ESP_ERR_INVALID_STATE;
    }
    if ((int)kind < 0 || kind >= LOG_STORE_KIND_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!data || len == 0 || len > LOG_STORE_MAX_RECORD_LEN) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t rc = rotate_if_needed(kind, len);
    if (rc != ESP_OK) {
        return rc;
    }

    char path[600];
    segment_path(kind, s_state[kind].newest_idx, path, sizeof(path));

    /* DEGRADE, DON'T WEDGE: a failed fopen/fwrite/fclose here (full or
     * failing filesystem, a directory sitting where the segment file should
     * be, anything) drops this one record and returns ESP_FAIL. It never
     * retries and never touches any state that would leave the store
     * inconsistent for the NEXT call -- s_state[kind] is only advanced
     * further below, after a successful write. Binary mode ("ab") on
     * purpose: a record's bytes may be any value, including 0x0A/0x00, so
     * text-mode translation (CRLF rewriting on Windows host tests) must
     * never touch them. */
    FILE *f = fopen(path, "ab");
    if (!f) {
        return ESP_FAIL;
    }
    uint8_t len_prefix[2] = { (uint8_t)(len & 0xFFu), (uint8_t)((len >> 8) & 0xFFu) };
    int wrote_ok = (fwrite(len_prefix, 1, sizeof(len_prefix), f) == sizeof(len_prefix)) &&
                   (fwrite(data, 1, len, f) == len);
    int close_ok = (fclose(f) == 0);
    if (!wrote_ok || !close_ok) {
        return ESP_FAIL;
    }

    trim_to_cap(kind);

    if (save_manifest(kind) != ESP_OK) {
        /* The record itself is safely on disk; losing the manifest update
         * only risks re-scanning/rotation drift on the next boot, not data
         * loss or a wedge -- still reported so a caller/test can see it. */
        return ESP_FAIL;
    }
    return ESP_OK;
}

size_t log_store_total_bytes(log_store_kind_t kind)
{
    if (!s_init || (int)kind < 0 || kind >= LOG_STORE_KIND_COUNT) {
        return 0;
    }
    kind_state_t *st = &s_state[kind];
    if (!st->has_data) {
        return 0;
    }
    size_t total = 0;
    for (size_t idx = st->oldest_idx; idx <= st->newest_idx; idx++) {
        char path[600];
        segment_path(kind, idx, path, sizeof(path));
        total += (size_t)file_size_or_zero(path);
    }
    return total;
}

size_t log_store_segment_count(log_store_kind_t kind)
{
    if (!s_init || (int)kind < 0 || kind >= LOG_STORE_KIND_COUNT) {
        return 0;
    }
    kind_state_t *st = &s_state[kind];
    if (!st->has_data) {
        return 0;
    }
    return st->newest_idx - st->oldest_idx + 1;
}

struct log_store_reader {
    log_store_kind_t kind;
    size_t           idx;
    size_t           newest_idx;
    bool             has_data;
    FILE            *fp;
    size_t           skipped; /* AUDIT5 LOW-6: zero-length records passed over by _next() */
};

log_store_reader_t *log_store_reader_open(log_store_kind_t kind)
{
    log_store_reader_t *rd = (log_store_reader_t *)calloc(1, sizeof(*rd));
    if (!rd) {
        return NULL;
    }
    rd->kind = kind;
    rd->fp = NULL;

    if (!s_init || (int)kind < 0 || kind >= LOG_STORE_KIND_COUNT) {
        rd->has_data = false;
        return rd;
    }
    kind_state_t *st = &s_state[kind];
    rd->has_data = st->has_data;
    rd->idx = st->oldest_idx;
    rd->newest_idx = st->newest_idx;
    return rd;
}

static bool reader_open_current(log_store_reader_t *rd)
{
    char path[600];
    segment_path(rd->kind, rd->idx, path, sizeof(path));
    rd->fp = fopen(path, "rb"); /* binary mode -- see log_store_append()'s "ab" comment */
    return rd->fp != NULL;
}

bool log_store_reader_next(log_store_reader_t *rd, void *out, size_t cap, size_t *out_len)
{
    if (!rd || !out || cap == 0 || !rd->has_data) {
        return false;
    }

    for (;;) {
        if (!rd->fp) {
            if (rd->idx > rd->newest_idx) {
                return false;
            }
            if (!reader_open_current(rd)) {
                /* Missing/unreadable segment -- skip it rather than wedge
                 * the reader; this is the read-side half of "degrades
                 * safely", matching log_store_append()'s write-side
                 * behaviour. */
                rd->idx++;
                continue;
            }
        }

        uint8_t len_prefix[2];
        size_t got = fread(len_prefix, 1, sizeof(len_prefix), rd->fp);
        if (got != sizeof(len_prefix)) {
            /* End of this segment (clean EOF or a short/corrupt trailing
             * prefix) -- either way, move on to the next segment rather
             * than wedge the reader. */
            fclose(rd->fp);
            rd->fp = NULL;
            rd->idx++;
            continue;
        }
        size_t rec_len = (size_t)len_prefix[0] | ((size_t)len_prefix[1] << 8);
        if (rec_len == 0) {
            /* AUDIT5 LOW-6: a 00 00 prefix (flash zero-fill / corruption) is not a record. Handing it out made the
             * HTTP stream send a 0-byte chunk, which ends the response and silently drops every later record.
             * Pass over it, count it, and keep reading the next prefix. */
            rd->skipped++;
            continue;
        }

        /* Read the full record into a bounded scratch buffer regardless of
         * `cap` so a short caller buffer truncates safely instead of
         * leaving the file position mid-record for the next call. */
        uint8_t scratch[LOG_STORE_MAX_RECORD_LEN];
        size_t to_read = rec_len > sizeof(scratch) ? sizeof(scratch) : rec_len;
        size_t read_now = fread(scratch, 1, to_read, rd->fp);
        if (rec_len > sizeof(scratch)) {
            /* Corrupt/oversized length prefix -- skip the excess bytes we
             * cannot buffer so the stream resyncs at the next record. */
            fseek(rd->fp, (long)(rec_len - sizeof(scratch)), SEEK_CUR);
        }
        if (read_now != to_read) {
            fclose(rd->fp);
            rd->fp = NULL;
            rd->idx++;
            continue;
        }

        /* Bound the copy by what was actually READ INTO `scratch`, not by
         * the on-disk length prefix (REVIEW 2026-09-02). rec_len comes off
         * flash and can be anything up to 65535 after a single corrupted
         * byte; `scratch` is only LOG_STORE_MAX_RECORD_LEN, and the excess
         * is fseek'd over above rather than buffered. Using rec_len here
         * meant that with a caller `cap` larger than LOG_STORE_MAX_RECORD_
         * LEN the memcpy read min(rec_len, cap) bytes out of a
         * LOG_STORE_MAX_RECORD_LEN buffer -- an out-of-bounds stack read of
         * up to ~64 KiB, triggerable by one bad byte in a log segment.
         * Today's only caller (log_http.c) passes cap ==
         * LOG_STORE_MAX_RECORD_LEN, which masked it; that is a property of
         * the caller, not of this function's contract. *out_len is clamped
         * the same way so a caller can never be told about bytes that were
         * never delivered. */
        size_t usable = read_now < cap ? read_now : cap;
        memcpy(out, scratch, usable);
        if (out_len) {
            *out_len = usable;
        }
        return true;
    }
}

size_t log_store_reader_skipped(const log_store_reader_t *rd)
{
    return rd ? rd->skipped : 0;
}

void log_store_reader_close(log_store_reader_t *rd)
{
    if (!rd) {
        return;
    }
    if (rd->fp) {
        fclose(rd->fp);
    }
    free(rd);
}
