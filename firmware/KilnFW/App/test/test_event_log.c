// Host tests for App/drivers/persist/event_log.c -- event_log_encode()/
// event_log_decode(), the fixed 32-byte binary record format flash logging
// moved to (2026-09-02, event_log.h's file banner). Pure encode/decode only
// -- event_log_emit() (the esp_timer_get_time()/flash-worker device glue)
// lives in the SEPARATE event_log_emit.c and is not built here, same split
// telemetry_format.c/telemetry_log.c already use.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "../drivers/persist/event_log.h"

// ---------------------------------------------------------------------------
// Round trip: encode then decode returns the same values.
// ---------------------------------------------------------------------------
static void test_round_trip(void)
{
    TEST_SECTION("event_log: encode/decode round-trips every field");

    event_log_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.severity = EVENT_LOG_SEV_ERROR;
    ev.source = EVENT_LOG_SRC_FIRING;
    ev.code = EVENT_CODE_FIRING_FAULTED;
    ev.zone = 2;
    ev.uptime_s = 123456u;
    ev.arg = -77;
    strncpy(ev.note, "guard7", sizeof(ev.note));

    uint8_t rec[EVENT_LOG_RECORD_SIZE];
    event_log_encode(&ev, rec);

    TEST_CHECK(sizeof(rec) == 32u, "record size is exactly 32 bytes");
    TEST_CHECK(rec[0] == EVENT_LOG_RECORD_MAGIC, "byte 0 is the magic byte");
    TEST_CHECK(rec[1] == EVENT_LOG_RECORD_VERSION, "byte 1 is the version byte");

    event_log_event_t out;
    memset(&out, 0xAA, sizeof(out)); /* poison, so a field decode skips would show up as 0xAA, not 0 */
    TEST_CHECK(event_log_decode(rec, &out), "decode succeeds on a record it just encoded");
    TEST_CHECK(out.severity == EVENT_LOG_SEV_ERROR, "severity round-trips");
    TEST_CHECK(out.source == EVENT_LOG_SRC_FIRING, "source round-trips");
    TEST_CHECK(out.code == EVENT_CODE_FIRING_FAULTED, "code round-trips");
    TEST_CHECK(out.zone == 2, "zone round-trips");
    TEST_CHECK(out.uptime_s == 123456u, "uptime_s round-trips");
    TEST_CHECK(out.arg == -77, "negative arg round-trips (sign-correct)");
    TEST_CHECK(strcmp(out.note, "guard7") == 0, "note text round-trips");
}

// ---------------------------------------------------------------------------
// Sentinel zone value and a max-magnitude negative arg both survive.
// ---------------------------------------------------------------------------
static void test_edge_values(void)
{
    TEST_SECTION("event_log: sentinel zone and extreme arg values round-trip");

    event_log_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.severity = EVENT_LOG_SEV_INFO;
    ev.source = EVENT_LOG_SRC_AUTOTUNE;
    ev.code = EVENT_CODE_TUNE_STARTED;
    ev.zone = EVENT_LOG_ZONE_NONE;
    ev.uptime_s = 0xFFFFFFFFu;
    ev.arg = INT32_MIN;
    /* No note -- proves an empty note round-trips as an empty string, not
     * garbage. */

    uint8_t rec[EVENT_LOG_RECORD_SIZE];
    event_log_encode(&ev, rec);

    event_log_event_t out;
    TEST_CHECK(event_log_decode(rec, &out), "decode succeeds");
    TEST_CHECK(out.zone == EVENT_LOG_ZONE_NONE, "zone-none sentinel round-trips");
    TEST_CHECK(out.uptime_s == 0xFFFFFFFFu, "max uptime_s round-trips");
    TEST_CHECK(out.arg == INT32_MIN, "INT32_MIN arg round-trips");
    TEST_CHECK(out.note[0] == '\0', "empty note decodes as an empty string");
}

// ---------------------------------------------------------------------------
// A note exactly EVENT_LOG_NOTE_LEN bytes long (no room for a NUL) still
// decodes as a valid, NUL-terminated string -- never reads past the field.
// ---------------------------------------------------------------------------
static void test_note_fills_field_exactly(void)
{
    TEST_SECTION("event_log: a note filling the whole field still NUL-terminates on decode");

    event_log_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.severity = EVENT_LOG_SEV_WARN;
    ev.source = EVENT_LOG_SRC_SYSTEM;
    ev.code = 0;
    ev.zone = EVENT_LOG_ZONE_NONE;
    /* Exactly EVENT_LOG_NOTE_LEN non-NUL bytes -- longer input is expected
     * to truncate safely, not overrun encode's fixed-size output. */
    memset(ev.note, 'x', sizeof(ev.note));

    uint8_t rec[EVENT_LOG_RECORD_SIZE];
    event_log_encode(&ev, rec);

    event_log_event_t out;
    TEST_CHECK(event_log_decode(rec, &out), "decode succeeds");
    bool nul_terminated = false;
    for (size_t i = 0; i < EVENT_LOG_NOTE_LEN; i++) {
        if (out.note[i] == '\0') {
            nul_terminated = true;
            break;
        }
    }
    TEST_CHECK(nul_terminated, "decoded note is NUL-terminated within EVENT_LOG_NOTE_LEN even when the field is full");
}

// ---------------------------------------------------------------------------
// A record from the OLD text-line format (or any garbage) is refused, not
// misread as a valid event. This is the compatibility contract:
// FLASH_BUDGET.md's migration note says an old flash log is refused
// with a clear signal, never silently misdecoded.
// ---------------------------------------------------------------------------
static void test_decode_refuses_bad_magic(void)
{
    TEST_SECTION("event_log: decode refuses a record with the wrong magic/version");

    /* First bytes of an old-format text line, "KTEL1 FIRE t=..." -- 'K' is
     * 0x4B, nowhere near EVENT_LOG_RECORD_MAGIC (0xE7), by construction
     * (see event_log.h's file banner on why that was chosen). */
    uint8_t old_text[EVENT_LOG_RECORD_SIZE];
    memcpy(old_text, "KTEL1 FIRE t=1234 st=RUN", 25);
    memset(old_text + 25, 0, sizeof(old_text) - 25);

    event_log_event_t out;
    memset(&out, 0, sizeof(out));
    TEST_CHECK(!event_log_decode(old_text, &out), "old-format text bytes are refused, not decoded");

    /* Right magic, wrong version -- a genuinely future/older format. */
    uint8_t wrong_version[EVENT_LOG_RECORD_SIZE];
    memset(wrong_version, 0, sizeof(wrong_version));
    wrong_version[0] = EVENT_LOG_RECORD_MAGIC;
    wrong_version[1] = (uint8_t)(EVENT_LOG_RECORD_VERSION + 1u);
    TEST_CHECK(!event_log_decode(wrong_version, &out), "an unrecognized version byte is refused, not decoded");

    /* All-zero bytes (an unwritten/erased flash region, or a truncated
     * read) must not be misread as a valid record either. */
    uint8_t zeros[EVENT_LOG_RECORD_SIZE];
    memset(zeros, 0, sizeof(zeros));
    TEST_CHECK(!event_log_decode(zeros, &out), "all-zero bytes are refused, not decoded as a valid event");
}

// WP7b: the witness codes 7-9 (WITNESS_CONE.md sec 7) round-trip; arg packing (new_dwell_min << 16) | old_dwell_min.
static void test_witness_codes(void)
{
    TEST_SECTION("event_log: witness codes 7, 8, 9 round-trip with their args and 15-character notes");
    TEST_CHECK(EVENT_CODE_FIRING_WITNESS == 7 && EVENT_CODE_FIRING_WITNESS_LEARN == 8 && EVENT_CODE_FIRING_WITNESS_TRIM == 9,
               "the code numbers are the documented 7, 8, 9");
    TEST_CHECK(EVENT_CODE_SYS_ELEMENTS == 35, "AGEFW-2: the element ageing event code is the documented 35 (the Python decoder names it ELEMENTS)");
    TEST_CHECK(EVENT_CODE_FIRING_LEADBACK_DEFER == 11, "LEADBACK review: the deferral event code is the documented 11 (the Python decoder names it LEADBACK_DEFER)");
    TEST_CHECK(EVENT_CODE_FIRING_WELD == 12, "WELD-REPORT: the stuck-relay event code is the documented 12 (the Python decoder names it WELD)");
    TEST_CHECK(EVENT_CODE_FIRING_G4_FOLLOW == 10, "g4follow: the hand-off event code is the documented 10 (the Python decoder names it G4_FOLLOW)");
    TEST_CHECK(EVENT_CODE_FIRING_TC_LOST == 13 && EVENT_CODE_FIRING_TC_BACK == 14, "LEFTOVERS-1: the thermocouple ride-through event codes are the documented 13 and 14 (the Python decoder names them)");
    const struct { int code; int32_t arg; const char *note; } c[3] = {
        {EVENT_CODE_FIRING_WITNESS, (int32_t)((95u << 16) | 80u), "05H 320 -14.3r"},
        {EVENT_CODE_FIRING_WITNESS_LEARN, -35, "z2 +9.0 big"},
        {EVENT_CODE_FIRING_WITNESS_TRIM, 60, "seg4 +6.0"},
    };
    for (int i = 0; i < 3; i++) {
        event_log_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.severity = EVENT_LOG_SEV_INFO;
        ev.source = EVENT_LOG_SRC_FIRING;
        ev.code = (uint8_t)c[i].code;
        ev.zone = 1;
        ev.uptime_s = 1000u + (uint32_t)i;
        ev.arg = c[i].arg;
        strncpy(ev.note, c[i].note, sizeof(ev.note));
        uint8_t rec[EVENT_LOG_RECORD_SIZE];
        event_log_encode(&ev, rec);
        event_log_event_t out;
        memset(&out, 0xAA, sizeof(out));
        TEST_CHECK(event_log_decode(rec, &out), "decodes");
        TEST_CHECK(out.code == c[i].code && out.arg == c[i].arg && strcmp(out.note, c[i].note) == 0 && out.zone == 1,
                   "code, arg, note and zone round-trip");
        TEST_CHECK(strlen(c[i].note) <= 15u, "the note fits 15 characters (NUL kept)");
    }
    TEST_CHECK((int)(((95u << 16) | 80u) >> 16) == 95 && (int)(((95u << 16) | 80u) & 0xFFFF) == 80, "dwell arg halves unpack");
}

/* AUDIT5 LOW-6: what the log download may send, and the marker it ends with. */
static void test_stream_record_filter_and_marker(void)
{
    TEST_SECTION("event_log: stream filter refuses zero-length / wrong-size / bad-magic records; marker decodes");
    uint8_t good[EVENT_LOG_RECORD_SIZE];
    event_log_event_t ev = { .severity = EVENT_LOG_SEV_INFO, .source = EVENT_LOG_SRC_FIRING, .code = 1, .zone = 0,
                             .uptime_s = 5, .arg = 7 };
    event_log_encode(&ev, good);
    TEST_CHECK(event_log_stream_record_ok(good, sizeof(good)), "a whole record passes");
    TEST_CHECK(!event_log_stream_record_ok(good, 0), "zero-length is refused (a 0-byte chunk would end the response)");
    TEST_CHECK(!event_log_stream_record_ok(good, sizeof(good) - 1), "a short record is refused");
    uint8_t bad[EVENT_LOG_RECORD_SIZE];
    memcpy(bad, good, sizeof(bad));
    bad[0] ^= 0xFF;
    TEST_CHECK(!event_log_stream_record_ok(bad, sizeof(bad)), "bad magic is refused");
    TEST_CHECK(!event_log_stream_record_ok(NULL, sizeof(good)), "NULL is refused");

    uint8_t mark[EVENT_LOG_RECORD_SIZE];
    event_log_encode_skipped_marker(3, mark);
    event_log_event_t d;
    TEST_CHECK(event_log_decode(mark, &d) && d.source == EVENT_LOG_SRC_SYSTEM && d.code == EVENT_CODE_SYS_LOG_SKIPPED &&
                   d.arg == 3 && event_log_stream_record_ok(mark, sizeof(mark)),
               "the marker is a normal record naming how many were left out");
}

int main(void)
{
    test_stream_record_filter_and_marker();
    test_witness_codes();
    test_round_trip();
    test_edge_values();
    test_note_fills_field_exactly();
    test_decode_refuses_bad_magic();

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
