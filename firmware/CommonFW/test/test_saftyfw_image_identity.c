/* Host-native test for saftyfw_image_identity.{c,h} -- the pure scanner both
 * SaftyFW and KilnFW share to find the build-identity record embedded in a
 * SaftyFW slot image. Covers TODO.md 9.4's link_protocol_version field and
 * the SAFTYFW_IMAGE_IDENTITY_RECORD_VERSION 1 -> 2 bump: a record_version 1
 * image (the shape every SaftyFW image had before this field existed) must
 * be treated as structurally invalid -- "unknown", never misread as
 * declaring link_protocol_version 0.
 *
 * Exits 0 and prints "ALL PASS" if every check passes; on first failure
 * prints which one and exits 1. */

#include <stdio.h>
#include <string.h>

#include "kilnlink/saftyfw_image_identity.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                    \
    do {                                                                    \
        if (!(cond)) {                                                      \
            printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__);          \
            g_failures++;                                                   \
        }                                                                   \
    } while (0)

static saftyfw_image_identity_t make_valid_record(uint16_t link_protocol_version)
{
    saftyfw_image_identity_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic0 = SAFTYFW_IMAGE_IDENTITY_MAGIC0;
    rec.magic1 = SAFTYFW_IMAGE_IDENTITY_MAGIC1;
    rec.record_version = SAFTYFW_IMAGE_IDENTITY_RECORD_VERSION;
    rec.dirty = 0;
    rec.commit_len = 7;
    memcpy(rec.commit, "abc1234", 7);
    rec.config_format_version = 3;
    rec.link_protocol_version = link_protocol_version;
    rec.magic_end = SAFTYFW_IMAGE_IDENTITY_MAGIC_END;
    return rec;
}

static void test_valid_record_round_trips_link_protocol_version(void)
{
    saftyfw_image_identity_t rec = make_valid_record(16);
    CHECK(saftyfw_image_identity_is_valid(&rec), "record_version 2 record with all magics is valid");

    uint8_t buf[SAFTYFW_IMAGE_IDENTITY_SIZE];
    memcpy(buf, &rec, sizeof(rec));

    saftyfw_image_identity_t out;
    memset(&out, 0, sizeof(out));
    bool found = saftyfw_image_identity_find(buf, sizeof(buf), &out);
    CHECK(found, "scanner finds a record filling the whole buffer exactly");
    CHECK(out.link_protocol_version == 16, "scanner round-trips link_protocol_version 16");
    CHECK(out.config_format_version == 3, "scanner round-trips config_format_version unchanged");
}

static void test_record_version_1_is_rejected_not_misread_as_zero(void)
{
    /* This is the exact backward-compatibility guarantee the record_version
     * bump's doc comment promises: an image built before link_protocol_version
     * existed reads back its trailing field as whatever the old `reserved`
     * writer put there (0, by convention) but must never be reported as "this
     * image declares link protocol 0" -- record_version 1 must fail
     * is_valid() outright so callers see "unknown", not a fabricated
     * mismatch. */
    saftyfw_image_identity_t rec = make_valid_record(0);
    rec.record_version = 1;
    CHECK(!saftyfw_image_identity_is_valid(&rec), "record_version 1 is rejected by is_valid()");

    uint8_t buf[SAFTYFW_IMAGE_IDENTITY_SIZE];
    memcpy(buf, &rec, sizeof(rec));
    saftyfw_image_identity_t out;
    memset(&out, 0, sizeof(out));
    bool found = saftyfw_image_identity_find(buf, sizeof(buf), &out);
    CHECK(!found, "scanner does not find a record_version 1 record as valid");
}

static void test_unrecognised_future_version_is_rejected(void)
{
    saftyfw_image_identity_t rec = make_valid_record(16);
    rec.record_version = 3;
    CHECK(!saftyfw_image_identity_is_valid(&rec), "an unrecognised future record_version is rejected, not guessed at");
}

static void test_bad_magic_is_rejected(void)
{
    saftyfw_image_identity_t rec = make_valid_record(16);
    rec.magic1 ^= 1u;
    CHECK(!saftyfw_image_identity_is_valid(&rec), "a corrupted magic1 is rejected");
}

static void test_bad_trailer_is_rejected(void)
{
    saftyfw_image_identity_t rec = make_valid_record(16);
    rec.magic_end ^= 1u;
    CHECK(!saftyfw_image_identity_is_valid(&rec), "a corrupted magic_end trailer is rejected");
}

static void test_commit_len_out_of_bounds_is_rejected(void)
{
    saftyfw_image_identity_t rec = make_valid_record(16);
    rec.commit_len = (uint8_t)(SAFTYFW_IMAGE_IDENTITY_COMMIT_MAX + 1u);
    CHECK(!saftyfw_image_identity_is_valid(&rec), "commit_len past COMMIT_MAX is rejected");
}

static void test_find_null_safe_and_short_buffer(void)
{
    CHECK(!saftyfw_image_identity_is_valid(NULL), "is_valid(NULL) is false, not a crash");

    saftyfw_image_identity_t rec = make_valid_record(16);
    uint8_t buf[SAFTYFW_IMAGE_IDENTITY_SIZE];
    memcpy(buf, &rec, sizeof(rec));
    saftyfw_image_identity_t out;

    CHECK(!saftyfw_image_identity_find(buf, sizeof(buf) - 4u, &out),
          "a buffer shorter than one record never reports found");
    CHECK(!saftyfw_image_identity_find(NULL, sizeof(buf), &out), "find(NULL, ...) is false, not a crash");
}

static void test_find_scans_past_leading_garbage(void)
{
    /* The record does not have to start at offset 0 -- the scanner steps
     * 4 bytes at a time looking for the magic pair, which is the entire
     * point of "no fixed offset" in this file's own header comment. */
    saftyfw_image_identity_t rec = make_valid_record(16);
    uint8_t buf[64 + SAFTYFW_IMAGE_IDENTITY_SIZE];
    memset(buf, 0xAA, sizeof(buf));
    memcpy(buf + 64, &rec, sizeof(rec));

    saftyfw_image_identity_t out;
    memset(&out, 0, sizeof(out));
    bool found = saftyfw_image_identity_find(buf, sizeof(buf), &out);
    CHECK(found, "scanner finds a record offset into a larger buffer by leading garbage");
    CHECK(out.link_protocol_version == 16, "record found past leading garbage round-trips link_protocol_version");
}

static saftyfw_image_identity_v3_t make_v3(uint32_t caps)
{
    saftyfw_image_identity_v3_t r;
    memset(&r, 0, sizeof(r));
    r.magic0 = SAFTYFW_IMAGE_IDENTITY_MAGIC0;
    r.magic1 = SAFTYFW_IMAGE_IDENTITY_MAGIC1;
    r.record_version = SAFTYFW_IMAGE_IDENTITY_RECORD_VERSION_V3;
    r.commit_len = 7;
    memcpy(r.commit, "abc1234", 7);
    r.config_format_version = 3;
    r.link_protocol_version = 17;
    r.capability_flags = caps;
    r.magic_end = SAFTYFW_IMAGE_IDENTITY_MAGIC_END;
    return r;
}

static void test_v3_round_trip_and_coexistence_with_v2(void)
{
    uint8_t buf[32 + SAFTYFW_IMAGE_IDENTITY_SIZE + SAFTYFW_IMAGE_IDENTITY_V3_SIZE];
    memset(buf, 0xEE, sizeof(buf));
    saftyfw_image_identity_t v2 = make_valid_record(17);
    saftyfw_image_identity_v3_t v3 = make_v3(SAFTYFW_IMAGE_CAP_S7_PERSIST);
    memcpy(buf + 32, &v3, sizeof(v3)); /* v3 FIRST: the v2 scanner must skip it and still find v2 */
    memcpy(buf + 32 + sizeof(v3), &v2, sizeof(v2));
    saftyfw_image_identity_t o2;
    CHECK(saftyfw_image_identity_find(buf, sizeof(buf), &o2) && o2.record_version == 2 && o2.link_protocol_version == 17,
          "v2 scanner skips a preceding v3 record and finds the v2 one");
    saftyfw_image_identity_v3_t o3;
    CHECK(saftyfw_image_identity_find_v3(buf, sizeof(buf), &o3) && o3.capability_flags == SAFTYFW_IMAGE_CAP_S7_PERSIST,
          "v3 scanner finds the flags");
    CHECK(saftyfw_image_identity_find_caps(buf, sizeof(buf)) == SAFTYFW_IMAGE_CAP_S7_PERSIST, "find_caps returns the S7_PERSIST bit");
    CHECK(!saftyfw_image_identity_v3_is_valid(NULL), "v3 validator is NULL-safe");
}

static void test_v2_only_image_has_no_caps(void)
{
    uint8_t buf[SAFTYFW_IMAGE_IDENTITY_SIZE + 8];
    memset(buf, 0, sizeof(buf));
    saftyfw_image_identity_t v2 = make_valid_record(17);
    memcpy(buf, &v2, sizeof(v2));
    saftyfw_image_identity_t o2;
    CHECK(saftyfw_image_identity_find(buf, sizeof(buf), &o2), "v2-only image still found");
    CHECK(saftyfw_image_identity_find_caps(buf, sizeof(buf)) == 0u, "v2-only image reports no capabilities");
    saftyfw_image_identity_v3_t o3;
    CHECK(!saftyfw_image_identity_find_v3(buf, sizeof(buf), &o3), "v3 scanner finds nothing in a v2-only image");
}

static void test_v3_bad_trailer_and_version_rejected(void)
{
    saftyfw_image_identity_v3_t r = make_v3(1u);
    r.magic_end ^= 1u;
    CHECK(!saftyfw_image_identity_v3_is_valid(&r), "v3 bad trailer rejected");
    r = make_v3(1u);
    r.record_version = 4;
    CHECK(!saftyfw_image_identity_v3_is_valid(&r), "v3 unknown version rejected");
    r = make_v3(1u);
    r.commit_len = 0;
    CHECK(!saftyfw_image_identity_v3_is_valid(&r), "v3 commit_len 0 rejected");
    r = make_v3(1u);
    r.commit_len = (uint8_t)(SAFTYFW_IMAGE_IDENTITY_COMMIT_MAX + 1u);
    CHECK(!saftyfw_image_identity_v3_is_valid(&r), "v3 commit_len > COMMIT_MAX rejected");
    r = make_v3(1u);
    r.commit_len = SAFTYFW_IMAGE_IDENTITY_COMMIT_MAX;
    CHECK(saftyfw_image_identity_v3_is_valid(&r), "v3 commit_len == COMMIT_MAX accepted");
    r = make_v3(1u);
    r.dirty = 2;
    CHECK(!saftyfw_image_identity_v3_is_valid(&r), "v3 dirty > 1 rejected");
    r = make_v3(1u);
    r.magic1 ^= 1u;
    CHECK(!saftyfw_image_identity_v3_is_valid(&r), "v3 bad magic1 rejected");
    uint8_t shortbuf[SAFTYFW_IMAGE_IDENTITY_V3_SIZE - 4];
    memset(shortbuf, 0, sizeof(shortbuf));
    saftyfw_image_identity_v3_t o;
    CHECK(!saftyfw_image_identity_find_v3(shortbuf, sizeof(shortbuf), &o), "v3 scan short buffer false");
    CHECK(saftyfw_image_identity_find_caps(NULL, 0) == 0u, "find_caps NULL safe");
}

/* L1: the v3 capability bit is only granted when a valid v2 record in the same image says the same thing. */
static void test_v3_must_match_v2_to_grant_caps(void)
{
    uint8_t buf[SAFTYFW_IMAGE_IDENTITY_SIZE + SAFTYFW_IMAGE_IDENTITY_V3_SIZE];
    const saftyfw_image_identity_t v2 = make_valid_record(17);
    saftyfw_image_identity_v3_t v3 = make_v3(SAFTYFW_IMAGE_CAP_S7_PERSIST);
    CHECK(saftyfw_image_identity_v3_matches_v2(&v2, &v3), "matching v2/v3 agree");
    CHECK(!saftyfw_image_identity_v3_matches_v2(NULL, &v3) && !saftyfw_image_identity_v3_matches_v2(&v2, NULL),
          "matches_v2 NULL-safe");

    v3.commit[0] = 'x';
    memcpy(buf, &v2, sizeof(v2));
    memcpy(buf + sizeof(v2), &v3, sizeof(v3));
    CHECK(saftyfw_image_identity_find_caps(buf, sizeof(buf)) == 0u, "v3 with a different commit grants nothing");
    v3 = make_v3(SAFTYFW_IMAGE_CAP_S7_PERSIST);
    v3.commit_len = 6;
    CHECK(!saftyfw_image_identity_v3_matches_v2(&v2, &v3), "different commit_len mismatches");
    v3 = make_v3(SAFTYFW_IMAGE_CAP_S7_PERSIST);
    v3.dirty = 1;
    CHECK(!saftyfw_image_identity_v3_matches_v2(&v2, &v3), "different dirty mismatches");
    v3 = make_v3(SAFTYFW_IMAGE_CAP_S7_PERSIST);
    v3.config_format_version = 4;
    CHECK(!saftyfw_image_identity_v3_matches_v2(&v2, &v3), "different config format mismatches");
    v3 = make_v3(SAFTYFW_IMAGE_CAP_S7_PERSIST);
    v3.link_protocol_version = 16;
    CHECK(!saftyfw_image_identity_v3_matches_v2(&v2, &v3), "different link protocol mismatches");
    v3 = make_v3(SAFTYFW_IMAGE_CAP_S7_PERSIST);
    v3.commit[20] = 1; /* past commit_len: whole commit[] is compared */
    CHECK(!saftyfw_image_identity_v3_matches_v2(&v2, &v3), "different commit padding mismatches");

    v3 = make_v3(SAFTYFW_IMAGE_CAP_S7_PERSIST);
    memcpy(buf + sizeof(v2), &v3, sizeof(v3));
    CHECK(saftyfw_image_identity_find_caps(buf, sizeof(buf)) == SAFTYFW_IMAGE_CAP_S7_PERSIST, "matching pair grants");
    uint8_t v3only[SAFTYFW_IMAGE_IDENTITY_V3_SIZE];
    memcpy(v3only, &v3, sizeof(v3));
    CHECK(saftyfw_image_identity_find_caps(v3only, sizeof(v3only)) == 0u, "v3 without any v2 grants nothing");
}

int main(void)
{
    test_v3_round_trip_and_coexistence_with_v2();
    test_v2_only_image_has_no_caps();
    test_v3_bad_trailer_and_version_rejected();
    test_v3_must_match_v2_to_grant_caps();
    test_valid_record_round_trips_link_protocol_version();
    test_record_version_1_is_rejected_not_misread_as_zero();
    test_unrecognised_future_version_is_rejected();
    test_bad_magic_is_rejected();
    test_bad_trailer_is_rejected();
    test_commit_len_out_of_bounds_is_rejected();
    test_find_null_safe_and_short_buffer();
    test_find_scans_past_leading_garbage();

    if (g_failures == 0) {
        printf("ALL PASS\n");
        return 0;
    }
    printf("%d FAILURE(S)\n", g_failures);
    return 1;
}
