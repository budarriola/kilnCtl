// Host tests for App/drivers/persist/web_auth_store.c -- credential storage
// foundation, docs/WEB_AUTH_PLAN.md sections 2, 3, 11. Standalone executable
// (own g_test_failures/g_test_count), same convention as test_crash_report.c:
// direct-#include of the module under test so its statics stay reachable,
// real round trips through fake_kv.h's RAM-backed hal_kv fake.
#include <stddef.h>
#include <string.h>
#include <time.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "test_common.h"

#include "fake_kv.h"
#include "psa/crypto.h"

int g_test_failures = 0;
int g_test_count = 0;

// psa/crypto.h's host stub declares this `extern` (test_ota_http.c defines
// its own copy for its own executable) -- this standalone executable needs
// its own definition since it does not link test_ota_http.c.
psa_status_t g_stub_psa_import_key_result = PSA_SUCCESS;

#include "../drivers/http/readiness_http.h"
#include "../drivers/persist/web_auth_store.c"

// Direct-#include of the gesture state machine too (same convention as
// web_auth_store.c above) -- only this executable links both fake_kv.h and
// psa/crypto.h's host stub, so it is the one place the WIRED path (item
// 10's confirm step actually calling web_auth_store_clear_for_physical_
// reset()) can be exercised end-to-end. auth_reset_gesture.c itself has no
// I/O dependency and is otherwise tested standalone in
// test_auth_reset_gesture.c (the combined host-test executable); this file
// only adds the negative case that needs a real, wired, non-null seam:
// "a gesture that aborts partway must leave the stored credentials intact".
#include "../drivers/net/auth_reset_gesture.c"

static void reset_all(void)
{
    fake_kv_reset_all();
    fake_kv_set_write_safe_here(true);
    hal_kv_init_partition(NULL); // default `nvs` partition -- see this
                                  // module's own placement comment
}

static const uint8_t SALT_A[WEB_AUTH_SALT_LEN] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const uint8_t SALT_B[WEB_AUTH_SALT_LEN] = {
    16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1};

// Second-salt vector for the pinned-digest regression test below --
// distinct from SALT_A/SALT_B so the pinned vectors don't accidentally
// double as (and get silently protected by) the salt-differentiation
// assertions in test_hash_properties() above.
static const uint8_t SALT_C[WEB_AUTH_SALT_LEN] = {
    0xaa, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};

// --- CRC32 sanity: the standard test vector, same one boot_guard.c's own
// construction is checked against elsewhere in this tree. ---------------
static void test_crc32_vector(void)
{
    TEST_SECTION("CRC-32 standard test vector");
    uint32_t crc = kiln_crc32_le(0, (const uint8_t *)"123456789", 9);
    TEST_CHECK(crc == 0xCBF43926u, "CRC32(\"123456789\") must be the standard 0xCBF43926");
}

// Stored blobs written by an earlier build (former local CRC-32) must still
// verify. The policy blob is fully explicit; the two role blobs are filled
// with the byte pattern (i*7+3)&0xFF. Expected values are zlib CRC-32 of the
// same bytes, computed independently of this code.
static void test_crc32_old_stored_values(void)
{
    TEST_SECTION("stored blob CRC-32 values from an old build");
    web_auth_policy_blob_t pol;
    memset(&pol, 0, sizeof(pol));
    pol.version = 1u;
    pol.web_enabled = true;
    pol.lcd_enabled = false;
    pol.web_timeout_s = 900;
    pol.lcd_timeout_s = 300;
    TEST_CHECK(policy_blob_crc(&pol) == 0xD4C97DA7u, "policy blob CRC unchanged");

    web_auth_web_blob_t web;
    web_auth_lcd_blob_t lcd;
    for (size_t i = 0; i < sizeof(web); i++) ((uint8_t *)&web)[i] = (uint8_t)(i * 7u + 3u);
    for (size_t i = 0; i < sizeof(lcd); i++) ((uint8_t *)&lcd)[i] = (uint8_t)(i * 7u + 3u);
    TEST_CHECK(sizeof(web) == 196u && web_blob_crc(&web) == 0x13764321u, "web blob CRC unchanged");
    TEST_CHECK(sizeof(lcd) == 124u && lcd_blob_crc(&lcd) == 0x3A47AD39u, "lcd blob CRC unchanged");
}

// --- Password strength (item 3) -----------------------------------------
static void test_password_strength(void)
{
    TEST_SECTION("web_auth_password_check");

    TEST_CHECK(web_auth_password_check("short1X", NULL, NULL, NULL) == WEB_AUTH_PW_TOO_SHORT,
               "under 10 chars must be rejected");
    TEST_CHECK(web_auth_password_check("alllowercase", NULL, NULL, NULL) ==
                   WEB_AUTH_PW_ALL_LOWERCASE,
               "all-lowercase (even >=10 chars) must be rejected");
    TEST_CHECK(web_auth_password_check("GoodPass123", NULL, NULL, NULL) == WEB_AUTH_PW_OK,
               ">=10 chars with a non-lowercase char must pass");

    char too_long[70];
    memset(too_long, 'A', sizeof(too_long) - 1);
    too_long[0] = 'A';
    too_long[1] = 'b'; // keep it non-lowercase-only, isolate the length check
    too_long[sizeof(too_long) - 1] = '\0';
    TEST_CHECK(web_auth_password_check(too_long, NULL, NULL, NULL) == WEB_AUTH_PW_TOO_LONG,
               "over 64 chars must be rejected");

    TEST_CHECK(web_auth_password_check("Password12", NULL, NULL, NULL) ==
                   WEB_AUTH_PW_REJECTED_COMMON,
               "the literal word 'password' (case-insensitive) must be rejected");
    TEST_CHECK(web_auth_password_check("KilnPass12", NULL, NULL, NULL) ==
                   WEB_AUTH_PW_REJECTED_COMMON,
               "the literal word 'kiln' (case-insensitive) must be rejected");
    TEST_CHECK(web_auth_password_check("adminUser1", "adminUser1", NULL, NULL) ==
                   WEB_AUTH_PW_REJECTED_COMMON,
               "password equal to the username must be rejected");
    // Fixture-only placeholder strings, never a real credential: these
    // exercise the AP-SSID/AP-password rejection branches with obviously
    // synthetic values (see this task's "never write a real Wi-Fi
    // credential anywhere" constraint).
    TEST_CHECK(web_auth_password_check("FixtureSsidXX", NULL, "FixtureSsidXX", NULL) ==
                   WEB_AUTH_PW_REJECTED_COMMON,
               "password equal to the AP SSID must be rejected");
    TEST_CHECK(web_auth_password_check("FixtureApPwXX", NULL, NULL, "FixtureApPwXX") ==
                   WEB_AUTH_PW_REJECTED_COMMON,
               "password equal to the AP password must be rejected");
}

// --- PIN strength (item 3) ----------------------------------------------
static void test_pin_strength(void)
{
    TEST_SECTION("web_auth_pin_check");

    TEST_CHECK(web_auth_pin_check("123", NULL) == WEB_AUTH_PIN_TOO_SHORT,
               "under 4 digits must be rejected");
    TEST_CHECK(web_auth_pin_check("123456789", NULL) == WEB_AUTH_PIN_TOO_LONG,
               "over 8 digits must be rejected");
    TEST_CHECK(web_auth_pin_check("12a4", NULL) == WEB_AUTH_PIN_NOT_DIGITS,
               "a non-digit character must be rejected");
    TEST_CHECK(web_auth_pin_check("1234", NULL) == WEB_AUTH_PIN_OK,
               "4 digits, nothing to collide with, must pass");
    TEST_CHECK(web_auth_pin_check("1234", "1234") == WEB_AUTH_PIN_SAME_AS_OTHER,
               "a PIN equal to the other role's PIN must be rejected");
    TEST_CHECK(web_auth_pin_check("4321", "1234") == WEB_AUTH_PIN_OK,
               "a differing PIN against an existing other-role PIN must pass");

    // Boundary coverage (buffer-sweep gap 2): web_auth_pin_check() validates
    // length BEFORE any copy into a fixed-size buffer happens (the digits are
    // hashed via web_auth_hash_compute(), never memcpy'd into a
    // WEB_AUTH_PIN_MAX_LEN-sized field here) -- these two assertions are
    // ordinary boundary-value coverage of WEB_AUTH_PIN_MIN_LEN/_MAX_LEN, not
    // a buffer-overflow check. Exactly WEB_AUTH_PIN_MIN_LEN (4) digits was
    // already covered above ("4 digits, nothing to collide with, must
    // pass"); exactly WEB_AUTH_PIN_MAX_LEN (8) digits was not covered by any
    // existing test, only 9 (TOO_LONG) and 3 (TOO_SHORT) at one past each
    // bound.
    TEST_CHECK(web_auth_pin_check("12345678", NULL) == WEB_AUTH_PIN_OK,
               "exactly WEB_AUTH_PIN_MAX_LEN (8) digits must be accepted, not rejected as "
               "too long");
    TEST_CHECK(web_auth_pin_check("1234", NULL) == WEB_AUTH_PIN_OK,
               "exactly WEB_AUTH_PIN_MIN_LEN (4) digits must be accepted, not rejected as "
               "too short (re-asserted here alongside the max-length boundary above so both "
               "ends of the accepted range are pinned in one place)");
}

// Tiny local memmem -- MSVC's CRT has no memmem(); avoids pulling in a
// dependency just for one assertion.
static const void *memmem_local(const void *haystack, size_t hlen, const void *needle,
                                 size_t nlen)
{
    if (nlen == 0 || nlen > hlen) {
        return NULL;
    }
    const uint8_t *h = (const uint8_t *)haystack;
    for (size_t i = 0; i + nlen <= hlen; i++) {
        if (memcmp(h + i, needle, nlen) == 0) {
            return h + i;
        }
    }
    return NULL;
}

// --- Hashing: determinism, salt sensitivity, uniqueness (item 2) --------
static void test_hash_properties(void)
{
    TEST_SECTION("web_auth_hash_compute properties");

    uint8_t h1[WEB_AUTH_HASH_LEN], h2[WEB_AUTH_HASH_LEN], h3[WEB_AUTH_HASH_LEN];
    const char *pw = "SamePassword1";

    web_auth_hash_compute((const uint8_t *)pw, strlen(pw), SALT_A, 100, h1);
    web_auth_hash_compute((const uint8_t *)pw, strlen(pw), SALT_A, 100, h2);
    TEST_CHECK(web_auth_constant_time_equal(h1, h2, WEB_AUTH_HASH_LEN),
               "same secret+salt+iterations must hash identically");

    web_auth_hash_compute((const uint8_t *)pw, strlen(pw), SALT_B, 100, h3);
    TEST_CHECK(!web_auth_constant_time_equal(h1, h3, WEB_AUTH_HASH_LEN),
               "a different salt must produce a different hash");

    // Plaintext must never appear verbatim inside the derived hash bytes.
    TEST_CHECK(memmem_local(h1, WEB_AUTH_HASH_LEN, pw, strlen(pw)) == NULL,
               "the plaintext secret must not appear inside its own hash output");
}

// 2026-09-20 watchdog-crash fix regression test (CLAUDE.md: "a negative test
// must end with a forced full rebuild" -- see this repo's build gate for
// that; the two digests below were computed with `git diff` empty, i.e.
// against web_auth_hash_compute()'s PRE-FIX implementation -- one
// psa_import_key/psa_mac_compute/psa_destroy_key cycle per iteration -- via
// a standalone host harness linking this same file and psa/crypto.h's host
// stub (the deterministic fake HMAC below, NOT real cryptography -- see that
// stub's own header comment). They pin that no-longer-present
// implementation's exact output at the real WEB_AUTH_ITERATIONS count (not
// the smaller counts test_hash_properties() above uses) so the single-import
// optimization above is proven byte-identical to it, not merely
// "self-consistent". A password and PIN's derived hash format never
// changes across this fix -- an existing stored credential must keep
// verifying after this change ships.
// Fixed at a literal count, deliberately NOT WEB_AUTH_ITERATIONS -- these
// vectors were computed once, at 20000 rounds, and must stay reproducible
// regardless of what WEB_AUTH_ITERATIONS is set to for real logins today
// (2026-09-21: lowered to 2000 for the fast-logon change,
// docs/WEB_AUTH_PLAN.md section 2). web_auth_hash_compute() takes
// `iterations` as an explicit argument precisely so a pinned count like this
// one is independent of the production default.
#define PINNED_VECTOR_ITERATIONS 20000u

static void test_hash_compute_pinned_vectors(void)
{
    TEST_SECTION("web_auth_hash_compute: pinned digests at a fixed 20000 iterations "
                 "(byte-identical to the pre-fix per-iteration-import implementation)");

    static const uint8_t EXPECTED_VEC1[WEB_AUTH_HASH_LEN] = {
        0xaf, 0x7d, 0x4e, 0xe8, 0x6e, 0x66, 0xf3, 0x3f,
        0x39, 0x3c, 0x3a, 0x20, 0x2b, 0x41, 0x6f, 0x83,
        0x50, 0xb3, 0x7d, 0x7c, 0x5a, 0xaf, 0x5d, 0x69,
        0xb5, 0x4f, 0xd7, 0xa2, 0x09, 0x84, 0x22, 0xde};
    static const uint8_t EXPECTED_VEC2[WEB_AUTH_HASH_LEN] = {
        0x87, 0xd9, 0x70, 0x88, 0xe7, 0x81, 0x7c, 0xea,
        0x54, 0xc1, 0xbb, 0xb6, 0xc9, 0x24, 0x35, 0x02,
        0xa9, 0x2b, 0xf4, 0xd3, 0x7a, 0x3b, 0x64, 0xe8,
        0xe5, 0x09, 0x4d, 0x80, 0x94, 0x6f, 0x83, 0xba};

    const char *pw1 = "SuperSecretPassw0rd!";
    const char *pw2 = "AnotherOne_9876XYZ";
    uint8_t h1[WEB_AUTH_HASH_LEN], h2[WEB_AUTH_HASH_LEN];

    web_auth_hash_compute((const uint8_t *)pw1, strlen(pw1), SALT_A, PINNED_VECTOR_ITERATIONS, h1);
    web_auth_hash_compute((const uint8_t *)pw2, strlen(pw2), SALT_C, PINNED_VECTOR_ITERATIONS, h2);

    TEST_CHECK(web_auth_constant_time_equal(h1, EXPECTED_VEC1, WEB_AUTH_HASH_LEN),
               "vector 1 (pw1/SALT_A/full iteration count) must match the pre-fix pinned digest");
    TEST_CHECK(web_auth_constant_time_equal(h2, EXPECTED_VEC2, WEB_AUTH_HASH_LEN),
               "vector 2 (pw2/SALT_C/full iteration count) must match the pre-fix pinned digest");
}

// --- Set/verify round trip, correct and wrong password (item 2) --------
static void test_set_verify_password(void)
{
    TEST_SECTION("web_auth_store_set_password / verify_password");
    reset_all();

    TEST_CHECK(web_auth_store_password_configured(WEB_AUTH_ROLE_USER) == false,
               "role with nothing set must report not-configured");

    hal_status_t st = web_auth_store_set_password(WEB_AUTH_ROLE_USER, "operator",
                                                   "CorrectHorse1", SALT_A, false);
    TEST_CHECK(st == HAL_OK, "set_password on a fresh store must succeed");
    TEST_CHECK(web_auth_store_password_configured(WEB_AUTH_ROLE_USER) == true,
               "role must now report configured");

    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_USER, "CorrectHorse1") == true,
               "the correct password must verify");
    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_USER, "WrongPassword1") == false,
               "an incorrect password must be rejected");
    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_USER, "") == false,
               "an empty password must be rejected");

    // The other role must be untouched by setting this one.
    TEST_CHECK(web_auth_store_password_configured(WEB_AUTH_ROLE_ADMINISTRATOR) == false,
               "setting USER's password must not configure ADMINISTRATOR");

    // Plaintext must never appear in the persisted blob.
    web_auth_web_blob_t blob;
    hal_status_t rberr = load_blob(WEB_AUTH_KEY_WEB, &blob, sizeof(blob));
    TEST_CHECK(rberr == HAL_OK, "the just-written blob must be readable back");
    TEST_CHECK(memmem_local(&blob, sizeof(blob), "CorrectHorse1", strlen("CorrectHorse1")) ==
                   NULL,
               "the plaintext password must never appear in the persisted blob");
}

// Buffer-sweep gap 1: no existing test drove a username at exactly
// WEB_AUTH_USERNAME_MAX_LEN (32), the boundary the ca7a7d31 client-IP defect
// (a stored buffer one size smaller than its producer, silently truncating
// and colliding two distinct values) makes worth pinning explicitly for
// every fixed-size field sourced from outside this module. `username[33]`
// (WEB_AUTH_USERNAME_MAX_LEN + 1) must hold all 32 characters plus a NUL in
// byte 32, with nothing truncated.
static void test_username_exactly_max_length(void)
{
    TEST_SECTION("web_auth_store_set_password: username at exactly WEB_AUTH_USERNAME_MAX_LEN");
    reset_all();

    char username32[WEB_AUTH_USERNAME_MAX_LEN + 1];
    for (size_t i = 0; i < WEB_AUTH_USERNAME_MAX_LEN; i++) {
        username32[i] = (char)('A' + (i % 26));
    }
    username32[WEB_AUTH_USERNAME_MAX_LEN] = '\0';
    TEST_CHECK(strlen(username32) == WEB_AUTH_USERNAME_MAX_LEN,
               "test fixture sanity: username32 must be exactly 32 characters");

    hal_status_t st = web_auth_store_set_password(WEB_AUTH_ROLE_USER, username32,
                                                   "CorrectHorse1", SALT_A, false);
    TEST_CHECK(st == HAL_OK, "set_password with a 32-character username must succeed");

    web_auth_password_record_t rec;
    TEST_CHECK(web_auth_store_load_password(WEB_AUTH_ROLE_USER, &rec) == WEB_AUTH_LOAD_OK,
               "the record must load back");
    TEST_CHECK(memcmp(rec.username, username32, WEB_AUTH_USERNAME_MAX_LEN) == 0,
               "all 32 characters of the username must round-trip untruncated");
    TEST_CHECK(rec.username[WEB_AUTH_USERNAME_MAX_LEN] == '\0',
               "byte 32 (the record's 33rd byte, its only byte beyond the 32 payload "
               "characters) must be the NUL terminator");

    // One character past the documented limit: web_auth_store.h's
    // web_auth_store_set_password() doc comment says username is "truncated
    // to WEB_AUTH_USERNAME_MAX_LEN if longer" -- confirm that is what the
    // code actually does (truncate to the first 32 characters), not a
    // rejection and not an overflow into adjacent record fields. If this
    // ever disagreed with the header's documented behaviour that would be a
    // real defect to report, not something to paper over here.
    reset_all();
    char username33[WEB_AUTH_USERNAME_MAX_LEN + 2];
    for (size_t i = 0; i < WEB_AUTH_USERNAME_MAX_LEN + 1; i++) {
        username33[i] = (char)('a' + (i % 26));
    }
    username33[WEB_AUTH_USERNAME_MAX_LEN + 1] = '\0';
    TEST_CHECK(strlen(username33) == WEB_AUTH_USERNAME_MAX_LEN + 1,
               "test fixture sanity: username33 must be exactly 33 characters");

    st = web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, username33, "AdminPass123",
                                      SALT_B, false);
    TEST_CHECK(st == HAL_OK,
               "set_password with a 33-character (one over max) username must still succeed "
               "(documented as truncation, not rejection)");

    web_auth_password_record_t admin_rec;
    TEST_CHECK(web_auth_store_load_password(WEB_AUTH_ROLE_ADMINISTRATOR, &admin_rec) ==
                   WEB_AUTH_LOAD_OK,
               "the record must load back");
    TEST_CHECK(memcmp(admin_rec.username, username33, WEB_AUTH_USERNAME_MAX_LEN) == 0,
               "the stored username must be exactly the first 32 characters of the "
               "33-character input (silent truncation, per the documented contract)");
    TEST_CHECK(admin_rec.username[WEB_AUTH_USERNAME_MAX_LEN] == '\0',
               "the record's 33rd byte must be the NUL terminator that ends the truncated "
               "username, not the input's 33rd character");
}

// Finding 6 fix (2026-09-17 review): web_auth_store_verify_password() used
// to return early -- skipping the PBKDF2 pass entirely -- when the target
// role had never been provisioned (!rec.configured), while a provisioned
// role with a wrong password always paid the full PBKDF2 cost. That
// asymmetry is a timing oracle: a caller measuring response latency alone
// could distinguish "no such account" from "wrong password" without ever
// seeing a response body. This test proves both paths now run a real
// PBKDF2 pass by timing them against a THIRD call that is confirmed to
// return with no hashing at all (password == NULL, an unconditional early
// return that predates this fix and is not itself in question) -- the
// unconfigured-role and wrong-password paths must both take much longer
// than that true no-op, and be within the same order of magnitude as each
// other, rather than one of them being near-instant like the no-op.
// Wall time via QueryPerformanceCounter, minimum over several batches: load can only inflate a
// batch, never shrink it, so the minimum is the least-disturbed estimate of the path's cost.
static double qpc_s(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

static double time_verify_calls(web_auth_role_t role, const char *password, int reps)
{
    double best = 1e30;
    for (int rep = 0; rep < 9; rep++) {
        double start = qpc_s();
        for (int i = 0; i < reps; i++) {
            (void)web_auth_store_verify_password(role, password);
        }
        double d = qpc_s() - start;
        if (d < best) {
            best = d;
        }
    }
    return best;
}

static void test_verify_password_timing_oracle_closed(void)
{
    TEST_SECTION("web_auth_store_verify_password: no fast-path for an unconfigured role");
    reset_all();

    // Only USER is ever configured; ADMINISTRATOR is left unconfigured for
    // this whole test.
    hal_status_t st = web_auth_store_set_password(WEB_AUTH_ROLE_USER, "operator",
                                                   "CorrectHorse1", SALT_A, false);
    TEST_CHECK(st == HAL_OK, "set_password on a fresh store must succeed");
    TEST_CHECK(web_auth_store_password_configured(WEB_AUTH_ROLE_ADMINISTRATOR) == false,
               "ADMINISTRATOR must be left unconfigured for this test");

    const int reps = 20;
    // Confirmed true no-op: NULL password returns before touching the
    // store or hashing anything, on either role -- this is the "fast"
    // baseline the two paths under test must NOT resemble.
    double no_op_s = time_verify_calls(WEB_AUTH_ROLE_USER, NULL, reps);
    // The path this finding is about: role never provisioned.
    double unconfigured_s = time_verify_calls(WEB_AUTH_ROLE_ADMINISTRATOR, "AnyPassword1", reps);
    // The always-hashed comparison path: provisioned, wrong password.
    double wrong_password_s = time_verify_calls(WEB_AUTH_ROLE_USER, "WrongPassword1", reps);

    TEST_CHECK(unconfigured_s > no_op_s * 3.0,
               "an unconfigured role must run real PBKDF2 work, not return as fast as the "
               "confirmed NULL-password no-op");
    TEST_CHECK(wrong_password_s > no_op_s * 3.0,
               "sanity check: a provisioned role with a wrong password is the known-slow "
               "reference and must also clear the no-op bar");
    // Same order of magnitude in both directions -- guards against a fix
    // that merely swapped which side is fast rather than equalizing them.
    TEST_CHECK(unconfigured_s < wrong_password_s * 5.0 && wrong_password_s < unconfigured_s * 5.0,
               "the unconfigured-role path and the wrong-password path must cost about the "
               "same, not differ by an order of magnitude");
}

static void test_set_verify_pin(void)
{
    TEST_SECTION("web_auth_store_set_pin / verify_pin");
    reset_all();

    hal_status_t st = web_auth_store_set_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "13579", SALT_B);
    TEST_CHECK(st == HAL_OK, "set_pin on a fresh store must succeed");
    TEST_CHECK(web_auth_store_verify_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "13579") == true,
               "the correct PIN must verify");
    TEST_CHECK(web_auth_store_verify_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "99999") == false,
               "an incorrect PIN must be rejected");
    TEST_CHECK(web_auth_store_verify_pin(WEB_AUTH_ROLE_USER, "13579") == false,
               "a PIN set for one role must not verify for the other");

    // Review fix (2026-09-21, finding 5): set_pin() must keep stamping its
    // own WEB_AUTH_PIN_ITERATIONS (20000), never the 2000-round
    // WEB_AUTH_ITERATIONS the 2026-09-21 fast-web-logon decision applies to
    // passwords only.
    web_auth_pin_record_t pin_rec;
    TEST_CHECK(web_auth_store_load_pin(WEB_AUTH_ROLE_ADMINISTRATOR, &pin_rec) == WEB_AUTH_LOAD_OK,
               "test setup: the just-set PIN record loads back");
    TEST_CHECK(pin_rec.iterations == WEB_AUTH_PIN_ITERATIONS,
               "set_pin() stamps WEB_AUTH_PIN_ITERATIONS (20000), unaffected by the web-logon "
               "iteration cut");
}

static void test_set_password_stamps_the_web_iteration_count(void)
{
    TEST_SECTION("web_auth_store_set_password: stamps WEB_AUTH_ITERATIONS, distinct from the PIN's "
                 "own higher count (Finding 5)");
    reset_all();

    hal_status_t st = web_auth_store_set_password(WEB_AUTH_ROLE_USER, "operator", "UserPassword1", SALT_A, false);
    TEST_CHECK(st == HAL_OK, "test setup: set_password succeeds");

    web_auth_password_record_t rec;
    TEST_CHECK(web_auth_store_load_password(WEB_AUTH_ROLE_USER, &rec) == WEB_AUTH_LOAD_OK,
               "test setup: the just-set password record loads back");
    TEST_CHECK(rec.iterations == WEB_AUTH_ITERATIONS,
               "set_password() stamps WEB_AUTH_ITERATIONS (2000, the 2026-09-21 fast-logon count), "
               "never the PIN's higher WEB_AUTH_PIN_ITERATIONS");
    TEST_CHECK(WEB_AUTH_PIN_ITERATIONS != WEB_AUTH_ITERATIONS,
               "test sanity: the two constants must actually differ or this test proves nothing");
}

// --- Item 11: absent policy reads as both-off ---------------------------
static void test_policy_absent_is_off(void)
{
    TEST_SECTION("absent auth_policy record reads as both-off");
    reset_all();

    web_auth_policy_t pol;
    web_auth_load_status_t status = web_auth_store_load_policy(&pol);
    TEST_CHECK(status == WEB_AUTH_LOAD_ABSENT, "never-written policy must load ABSENT");
    TEST_CHECK(pol.web_enabled == false && pol.lcd_enabled == false,
               "an absent policy record's zeroed-out fields must read as both interfaces off");
    TEST_CHECK(web_auth_policy_effective_enabled(status, pol.web_enabled) == false,
               "effective_enabled(ABSENT) must collapse to false regardless of stored_enabled");
}

// --- AU-02: ever-enabled marker fails closed when the policy record is lost ---
static void drop_policy_key_only(void)
{
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, "kiln_auth", HAL_KV_MODE_READ_WRITE, NULL) == HAL_OK, "open kiln_auth");
    (void)hal_kv_erase_key(&h, "auth_policy");
    (void)hal_kv_commit(&h);
    hal_kv_close(&h);
}

static void test_au02_marker(void)
{
    web_auth_policy_t pol;
    web_auth_policy_t on = {.web_enabled = true, .lcd_enabled = false, .web_timeout_s = 600, .lcd_timeout_s = 600};
    web_auth_policy_t off = {.web_enabled = false, .lcd_enabled = false, .web_timeout_s = 600, .lcd_timeout_s = 600};

    TEST_SECTION("AU-02 fresh board: no record, no marker stays ABSENT (open)");
    reset_all();
    TEST_CHECK(web_auth_store_ever_enabled() == false, "fresh board has no marker");
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_ABSENT, "fresh board loads ABSENT");

    TEST_SECTION("AU-02 enabling auth sets the marker");
    reset_all();
    TEST_CHECK(web_auth_store_set_policy(&on) == HAL_OK, "enable");
    TEST_CHECK(web_auth_store_ever_enabled() == true, "marker set after enable");

    TEST_SECTION("AU-02 saving an all-off policy on a fresh board does not set the marker");
    reset_all();
    TEST_CHECK(web_auth_store_set_policy(&off) == HAL_OK, "save off");
    TEST_CHECK(web_auth_store_ever_enabled() == false, "no marker for an off policy");

    TEST_SECTION("AU-02 policy key lost with marker set reads UNREADABLE (fail closed)");
    reset_all();
    TEST_CHECK(web_auth_store_set_policy(&on) == HAL_OK, "enable");
    drop_policy_key_only();
    web_auth_load_status_t st = web_auth_store_load_policy(&pol);
    TEST_CHECK(st == WEB_AUTH_LOAD_UNREADABLE, "absent record + marker must be UNREADABLE");
    TEST_CHECK(web_auth_policy_effective_enabled(st, pol.web_enabled) == true, "effective_enabled must be true");

    TEST_SECTION("AU-02 an admin can recover: set_policy over UNREADABLE restores a readable record");
    TEST_CHECK(web_auth_store_set_policy(&on) == HAL_OK, "re-save policy");
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_OK, "policy loads OK again");
    TEST_CHECK(pol.web_enabled == true, "recovered policy is enabled");

    TEST_SECTION("AU-02 a disabled policy after enabling keeps the marker, loss is still closed");
    TEST_CHECK(web_auth_store_set_policy(&off) == HAL_OK, "disable");
    TEST_CHECK(web_auth_store_ever_enabled() == true, "marker persists after disable");
    drop_policy_key_only();
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_UNREADABLE, "still fail closed");

    TEST_SECTION("AU-02 clear_policy_and_marker returns to the fresh open state");
    TEST_CHECK(web_auth_store_clear_policy_and_marker() == true, "clear");
    TEST_CHECK(web_auth_store_ever_enabled() == false, "marker gone");
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_ABSENT, "policy ABSENT after clear");
    TEST_CHECK(web_auth_store_set_policy(&on) == HAL_OK, "enable");
    TEST_CHECK(web_auth_store_clear_policy_and_marker() == true, "clear with policy present");
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_ABSENT, "ABSENT, not UNREADABLE");
}

static void test_au02_provisioned_board_policy_loss_fails_closed(void)
{
    TEST_SECTION("AU-02 policy AND marker lost on a provisioned board fails closed");
    reset_all();
    static const uint8_t salt[WEB_AUTH_SALT_LEN] = {1, 2, 3};
    web_auth_policy_t pol;
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_ABSENT, "never provisioned: ABSENT (open)");
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "password1", salt, false) == HAL_OK,
               "set admin password");
    TEST_CHECK(web_auth_store_ever_enabled() == false, "no marker (lost or never set)");
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_OK && !pol.web_enabled,
               "RV-01: set_password stored a both-off policy (not UNREADABLE)");
    drop_policy_key_only();
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_UNREADABLE,
               "admin configured, policy and marker absent: UNREADABLE, not open");
    reset_all();
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_USER, "user", "password1", salt, false) == HAL_OK,
               "set user password");
    drop_policy_key_only();
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_UNREADABLE, "user-only credential also fails closed");

    // Unreadable (bad CRC) web credential blob counts as a credential record.
    reset_all();
    web_auth_web_blob_t wblob;
    memset(&wblob, 0, sizeof(wblob));
    wblob.version = WEB_AUTH_STORE_VERSION;
    wblob.crc32 = web_blob_crc(&wblob) ^ 0xFFu; // bad CRC
    TEST_CHECK(set_blob_verified(WEB_AUTH_KEY_WEB, &wblob, sizeof(wblob)) == HAL_OK, "seed bad-CRC web blob");
    TEST_CHECK(web_auth_store_ever_enabled() == false, "no marker with corrupt web blob");
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_UNREADABLE,
               "policy+marker absent, corrupt web blob: UNREADABLE, not open");
}

static void test_policy_set_and_load(void)
{
    TEST_SECTION("auth_policy set/load round trip");
    reset_all();

    web_auth_policy_t pol = {
        .web_enabled = true,
        .lcd_enabled = false,
        .web_timeout_s = 900,
        .lcd_timeout_s = -1,
    };
    TEST_CHECK(web_auth_store_set_policy(&pol) == HAL_OK, "set_policy must succeed");

    web_auth_policy_t out;
    web_auth_load_status_t status = web_auth_store_load_policy(&out);
    TEST_CHECK(status == WEB_AUTH_LOAD_OK, "a freshly-written policy must load OK");
    TEST_CHECK(out.web_enabled == true && out.lcd_enabled == false && out.web_timeout_s == 900 &&
                   out.lcd_timeout_s == -1,
               "loaded policy fields must match what was set");
    TEST_CHECK(web_auth_policy_effective_enabled(status, out.web_enabled) == true,
               "effective_enabled(OK, true) must be true");
}

// --- Item 12b: a record too new for this build must fail closed, never
// collapse to "no credentials set" -- the OTA-rollback-past-a-schema-bump
// case named explicitly in this task. -------------------------------------
static void test_upgrade_path_unreadable_fails_closed(void)
{
    TEST_SECTION("version-too-new policy record fails closed (item 12b upgrade path)");
    reset_all();

    // Write a policy blob with web_enabled=true so a real board would have
    // logged in before an OTA rollback landed an older build here.
    web_auth_policy_t pol = {.web_enabled = true, .lcd_enabled = true};
    TEST_CHECK(web_auth_store_set_policy(&pol) == HAL_OK, "seed a policy record");

    // Simulate "a future build wrote a newer schema this build cannot
    // parse": overwrite just the version field directly through the fake,
    // bypassing this module's own setter (which always stamps its own
    // current version) -- this is the only way to construct the rollback
    // scenario from a host test.
    web_auth_policy_blob_t blob;
    TEST_CHECK(load_blob(WEB_AUTH_KEY_POLICY, &blob, sizeof(blob)) == HAL_OK,
               "must be able to read back the seeded blob to mutate it");
    blob.version = WEB_AUTH_STORE_VERSION + 1;
    blob.crc32 = policy_blob_crc(&blob); // keep the CRC self-consistent; only
                                          // the version is "from the future"
    TEST_CHECK(set_blob_verified(WEB_AUTH_KEY_POLICY, &blob, sizeof(blob)) == HAL_OK,
               "must be able to persist the mutated blob");

    web_auth_policy_t out;
    web_auth_load_status_t status = web_auth_store_load_policy(&out);
    TEST_CHECK(status == WEB_AUTH_LOAD_UNREADABLE,
               "a version newer than this build knows must load UNREADABLE, not ABSENT and not OK");
    TEST_CHECK(web_auth_policy_effective_enabled(status, out.web_enabled) == true,
               "UNREADABLE must collapse to effective-enabled=true (fail closed, refuse login) "
               "rather than false (which would read as no auth required)");

    // And the credential record underneath must also refuse to authenticate
    // once its own blob is similarly unreadable -- fail closed end to end.
    web_auth_web_blob_t wblob;
    memset(&wblob, 0, sizeof(wblob));
    wblob.version = WEB_AUTH_STORE_VERSION + 1;
    wblob.crc32 = web_blob_crc(&wblob);
    TEST_CHECK(set_blob_verified(WEB_AUTH_KEY_WEB, &wblob, sizeof(wblob)) == HAL_OK,
               "seed an unreadable (future-versioned) web_auth blob");
    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_ADMINISTRATOR, "AnyPassword1") ==
                   false,
               "verify_password against an UNREADABLE record must always report false");
}

// --- The write-back-verification path itself: a write that lies about
// succeeding must be caught, not trusted -- see boot_guard_mark_healthy()'s
// history and this module's own set_blob_verified(). ----------------------
static void test_set_detects_lying_write(void)
{
    TEST_SECTION("set_password detects a write that reports success but changes nothing");
    reset_all();

    fake_kv_script_silent_set_noops(1);
    hal_status_t st = web_auth_store_set_password(WEB_AUTH_ROLE_USER, "operator",
                                                   "FirstPassword1", SALT_A, false);
    TEST_CHECK(st != HAL_OK,
               "a silently-noop'd write must be reported as a failure via read-back "
               "verification, not swallowed as success");
    TEST_CHECK(web_auth_store_password_configured(WEB_AUTH_ROLE_USER) == false,
               "the role must still read as not-configured after the lying write was caught");
}

// --- Item 11: enabling refused without an existing credential -- the
// underlying primitive (*_configured()) is what web_auth_policy_check_
// transition() below is built on. -----------------------------------------
static void test_enable_gate_primitive(void)
{
    TEST_SECTION("password_configured()/pin_configured() as the enable-gate primitive");
    reset_all();

    TEST_CHECK(web_auth_store_password_configured(WEB_AUTH_ROLE_ADMINISTRATOR) == false,
               "no credential yet -- a caller's enable-gate must see false here");
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "AdminPass123",
                                            SALT_A, false) == HAL_OK,
               "set the administrator credential");
    TEST_CHECK(web_auth_store_password_configured(WEB_AUTH_ROLE_ADMINISTRATOR) == true,
               "now the enable-gate primitive must see true");
}

// --- Item 11 acceptance: "enabling web auth with no administrator
// credential is refused; enabling clears all sessions and disabling does
// not." web_auth_policy_check_transition() is the one place this decision
// is made -- see its header comment for why it is not re-derived at the
// (out-of-scope-here) password-page call site. -----------------------------
static void test_policy_check_transition(void)
{
    TEST_SECTION("web_auth_policy_check_transition: enable gate + edge-triggered session clear");

    web_auth_policy_t off = {.web_enabled = false, .lcd_enabled = false};
    web_auth_policy_t web_on = {.web_enabled = true, .lcd_enabled = false};
    web_auth_policy_t lcd_on = {.web_enabled = false, .lcd_enabled = true};
    bool clear_web, clear_lcd;

    // SL-02: NEVER (-1) -> finite timeout clears web sessions; finite -> finite does not.
    {
        web_auth_policy_t nev = {.web_enabled = true, .web_timeout_s = -1};
        web_auth_policy_t fin = {.web_enabled = true, .web_timeout_s = 600};
        web_auth_policy_t fin2 = {.web_enabled = true, .web_timeout_s = 300};
        (void)web_auth_policy_check_transition(&nev, &fin, true, true, &clear_web, &clear_lcd);
        TEST_CHECK(clear_web, "SL-02: NEVER -> finite timeout clears web sessions");
        (void)web_auth_policy_check_transition(&fin, &fin2, true, true, &clear_web, &clear_lcd);
        TEST_CHECK(!clear_web, "SL-02: finite -> finite timeout keeps web sessions");
    }

    // Refused: turning web on with no administrator password configured.
    web_auth_policy_transition_t r = web_auth_policy_check_transition(
        &off, &web_on, /*admin_password_configured=*/false, /*admin_pin_configured=*/false,
        &clear_web, &clear_lcd);
    TEST_CHECK(r == WEB_AUTH_POLICY_TRANSITION_REFUSED_NO_WEB_CREDENTIAL,
               "enabling web auth with no administrator credential must be refused");
    TEST_CHECK(clear_web == false && clear_lcd == false,
               "a refused transition must report no session clears at all");

    // Refused: turning lcd on with no administrator PIN configured.
    r = web_auth_policy_check_transition(&off, &lcd_on, /*admin_password_configured=*/true,
                                          /*admin_pin_configured=*/false, &clear_web, &clear_lcd);
    TEST_CHECK(r == WEB_AUTH_POLICY_TRANSITION_REFUSED_NO_LCD_CREDENTIAL,
               "enabling lcd auth with no administrator PIN must be refused, independent of "
               "the web credential's state");

    // Allowed: turning web on (off -> on) with the credential present must
    // clear web sessions but never touch the (untouched) lcd session.
    r = web_auth_policy_check_transition(&off, &web_on, /*admin_password_configured=*/true,
                                          /*admin_pin_configured=*/false, &clear_web, &clear_lcd);
    TEST_CHECK(r == WEB_AUTH_POLICY_TRANSITION_OK, "enabling web with a credential must succeed");
    TEST_CHECK(clear_web == true && clear_lcd == false,
               "enabling web (off->on) must clear web sessions and only web sessions");

    // Allowed: re-saving an already-on policy (no edge) must NOT clear
    // sessions -- a caller changing only a timeout must not silently log
    // everyone out.
    r = web_auth_policy_check_transition(&web_on, &web_on, /*admin_password_configured=*/true,
                                          /*admin_pin_configured=*/false, &clear_web, &clear_lcd);
    TEST_CHECK(r == WEB_AUTH_POLICY_TRANSITION_OK, "re-saving an already-on policy must succeed");
    TEST_CHECK(clear_web == false,
               "re-saving an unchanged already-enabled policy must not clear sessions");

    // Allowed: disabling (on -> off) must never clear sessions ("sessions
    // become irrelevant but are kept").
    r = web_auth_policy_check_transition(&web_on, &off, /*admin_password_configured=*/true,
                                          /*admin_pin_configured=*/false, &clear_web, &clear_lcd);
    TEST_CHECK(r == WEB_AUTH_POLICY_TRANSITION_OK, "disabling web auth must succeed");
    TEST_CHECK(clear_web == false, "disabling web auth must NOT clear sessions -- they are kept");

    // NULL guard: never a valid call, but must never report OK or write
    // through NULL out-params.
    r = web_auth_policy_check_transition(NULL, &web_on, true, true, NULL, NULL);
    TEST_CHECK(r != WEB_AUTH_POLICY_TRANSITION_OK, "a NULL current policy must never resolve OK");
}

// --- Item 10: the physical reset's real entry point -----------------------
// web_auth_store_clear_for_physical_reset() -- the header had no clear entry
// point for the administrator credential before this task; it was added
// here (see web_auth_store.h's doc comment on the function) rather than
// reached around from auth_reset_gesture.c, which must never open the
// kiln_auth namespace itself (check_kiln_auth_config_isolation.ps1's
// allowlist names only web_auth_store.c/.h). Forward fix: this function
// used to also erase the policy record back to ABSENT, which plan section
// 10 forbids ("does not disable authentication ... does not clear any
// config") -- it now leaves the policy completely untouched, so the tests
// below assert the policy survives byte-for-byte rather than going ABSENT.
static void test_clear_for_physical_reset(void)
{
    TEST_SECTION("web_auth_store_clear_for_physical_reset -- administrator password AND "
                 "administrator LCD PIN cleared, user credentials/policy untouched");
    reset_all();

    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_USER, "operator", "UserPassword1",
                                            SALT_A, false) == HAL_OK,
               "set up: user password configured");
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "AdminPass123",
                                            SALT_B, false) == HAL_OK,
               "set up: administrator password configured");
    TEST_CHECK(web_auth_store_set_pin(WEB_AUTH_ROLE_USER, "1234", SALT_A) == HAL_OK,
               "set up: user PIN configured");
    TEST_CHECK(web_auth_store_set_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "5678", SALT_B) == HAL_OK,
               "set up: administrator PIN configured");
    web_auth_policy_t pol = {.web_enabled = true, .lcd_enabled = true,
                              .web_timeout_s = 300, .lcd_timeout_s = 60};
    TEST_CHECK(web_auth_store_set_policy(&pol) == HAL_OK, "set up: policy enabled and persisted");

    TEST_CHECK(web_auth_store_clear_for_physical_reset() == true,
               "the physical reset entry point reports success");

    web_auth_password_record_t admin_rec;
    TEST_CHECK(web_auth_store_load_password(WEB_AUTH_ROLE_ADMINISTRATOR, &admin_rec) ==
                   WEB_AUTH_LOAD_OK,
               "administrator record still loads OK (well-formed, just cleared)");
    TEST_CHECK(admin_rec.configured == false,
               "administrator no longer has a password configured after reset");
    TEST_CHECK(admin_rec.must_change == true,
               "administrator record's must_change is set true by the reset");
    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_ADMINISTRATOR, "AdminPass123") ==
                   false,
               "the old administrator password no longer verifies");

    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_USER, "UserPassword1") == true,
               "the user's password is untouched by an administrator-only reset");

    TEST_CHECK(web_auth_store_verify_pin(WEB_AUTH_ROLE_USER, "1234") == true,
               "the user's LCD PIN is untouched by the credential reset");

    // Item 4a fix (2026-09-17 adversarial review, 1179e2d3): this used to
    // assert the OPPOSITE -- that the administrator's LCD PIN survived a
    // physical reset untouched. That was the bug: the documented physical
    // four-corner reset gesture exists to recover a forgotten credential,
    // and a forgotten LCD PIN is exactly the situation it must be able to
    // recover from. The administrator's LCD PIN record is now cleared
    // alongside the web password.
    TEST_CHECK(web_auth_store_verify_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "5678") == false,
               "the administrator's LCD PIN no longer verifies after the physical reset -- "
               "a forgotten LCD PIN is exactly the failure this gesture must recover from");
    TEST_CHECK(web_auth_store_pin_configured(WEB_AUTH_ROLE_ADMINISTRATOR) == false,
               "administrator LCD PIN reads as not-configured after the reset");
    web_auth_pin_record_t admin_pin_rec;
    TEST_CHECK(web_auth_store_load_pin(WEB_AUTH_ROLE_ADMINISTRATOR, &admin_pin_rec) ==
                   WEB_AUTH_LOAD_OK,
               "administrator LCD PIN record still loads OK (well-formed, just cleared) -- "
               "the LCD blob as a whole is not corrupted by the reset");

    web_auth_policy_t loaded_pol;
    TEST_CHECK(web_auth_store_load_policy(&loaded_pol) == WEB_AUTH_LOAD_OK,
               "policy record is left exactly as the owner set it -- plan section 10 "
               "forbids clearing any config, including policy");
    TEST_CHECK(loaded_pol.web_enabled == true && loaded_pol.lcd_enabled == true,
               "policy fields are byte-for-byte what was seeded before the reset");
    TEST_CHECK(web_auth_policy_effective_enabled(WEB_AUTH_LOAD_OK, loaded_pol.web_enabled) ==
                   true,
               "auth stays enabled after the reset -- this is the new reachable state "
               "(enabled, no administrator credential configured) that section 11's "
               "login-path work must treat as a forced set-a-new-password flow");
}

static void test_clear_for_physical_reset_on_empty_store(void)
{
    TEST_SECTION("web_auth_store_clear_for_physical_reset -- safe against a never-written store");
    reset_all();

    TEST_CHECK(web_auth_store_clear_for_physical_reset() == true,
               "clearing an already-empty store still reports success");
    web_auth_policy_t loaded_pol;
    TEST_CHECK(web_auth_store_load_policy(&loaded_pol) == WEB_AUTH_LOAD_UNREADABLE,
               "RF2-04: the wipe leaves a present web blob (provisioned, fail closed); "
               "no policy was written");
    TEST_CHECK(web_auth_store_password_configured(WEB_AUTH_ROLE_ADMINISTRATOR) == false,
               "administrator still reads as not configured");
    TEST_CHECK(web_auth_store_pin_configured(WEB_AUTH_ROLE_ADMINISTRATOR) == false,
               "administrator LCD PIN still reads as not configured (item 4a: the LCD blob "
               "clear is exercised even when it was never written)");
}

// web_auth_store_clear_all_credentials() -- item 12b's "Clear login
// credentials" ADMIN route, distinct from both the physical reset gesture
// above (administrator-only) and a factory reset (never touches
// credentials at all): this clears BOTH roles' web passwords AND both
// roles' LCD PINs, and leaves the policy record completely untouched.
static void test_clear_all_credentials(void)
{
    TEST_SECTION("web_auth_store_clear_all_credentials -- both roles' passwords AND PINs "
                 "cleared, policy untouched");
    reset_all();

    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_USER, "operator", "UserPassword1",
                                            SALT_A, false) == HAL_OK,
               "set up: user password configured");
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "AdminPass123",
                                            SALT_B, false) == HAL_OK,
               "set up: administrator password configured");
    TEST_CHECK(web_auth_store_set_pin(WEB_AUTH_ROLE_USER, "1234", SALT_A) == HAL_OK,
               "set up: user PIN configured");
    TEST_CHECK(web_auth_store_set_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "5678", SALT_B) == HAL_OK,
               "set up: administrator PIN configured");
    web_auth_policy_t pol = {.web_enabled = true, .lcd_enabled = true,
                              .web_timeout_s = 300, .lcd_timeout_s = 60};
    TEST_CHECK(web_auth_store_set_policy(&pol) == HAL_OK, "set up: policy enabled and persisted");

    TEST_CHECK(web_auth_store_clear_all_credentials() == true,
               "clear_all_credentials reports success (every write confirmed by read-back)");

    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_ADMINISTRATOR, "AdminPass123") == false,
               "the old administrator password no longer verifies");
    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_USER, "UserPassword1") == false,
               "the old user password no longer verifies -- unlike the physical reset, the "
               "user record IS cleared by this action");
    TEST_CHECK(web_auth_store_verify_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "5678") == false,
               "the old administrator LCD PIN no longer verifies");
    TEST_CHECK(web_auth_store_verify_pin(WEB_AUTH_ROLE_USER, "1234") == false,
               "the old user LCD PIN no longer verifies");

    web_auth_password_record_t admin_rec;
    TEST_CHECK(web_auth_store_load_password(WEB_AUTH_ROLE_ADMINISTRATOR, &admin_rec) ==
                   WEB_AUTH_LOAD_OK,
               "administrator record still loads OK (well-formed, just cleared)");
    TEST_CHECK(admin_rec.configured == false, "administrator no longer configured");
    TEST_CHECK(admin_rec.must_change == true,
               "administrator record's must_change is set true, same as the physical reset");

    web_auth_password_record_t user_rec;
    TEST_CHECK(web_auth_store_load_password(WEB_AUTH_ROLE_USER, &user_rec) == WEB_AUTH_LOAD_OK,
               "user record still loads OK (well-formed, just cleared)");
    TEST_CHECK(user_rec.configured == false, "user no longer configured");

    web_auth_policy_t loaded_pol;
    TEST_CHECK(web_auth_store_load_policy(&loaded_pol) == WEB_AUTH_LOAD_OK,
               "policy record is left exactly as the owner set it -- this action clears "
               "credentials only, never any config");
    TEST_CHECK(loaded_pol.web_enabled == true && loaded_pol.lcd_enabled == true &&
                   loaded_pol.web_timeout_s == 300 && loaded_pol.lcd_timeout_s == 60,
               "policy fields are byte-for-byte what was seeded before the clear");
}

static void test_clear_all_credentials_on_empty_store(void)
{
    TEST_SECTION("web_auth_store_clear_all_credentials -- safe against a never-written store");
    reset_all();

    TEST_CHECK(web_auth_store_clear_all_credentials() == true,
               "clearing an already-empty store still reports success");
    web_auth_policy_t loaded_pol;
    TEST_CHECK(web_auth_store_load_policy(&loaded_pol) == WEB_AUTH_LOAD_UNREADABLE,
               "RF2-04: the wipe leaves a present web blob (provisioned, fail closed); "
               "no policy was written");
    TEST_CHECK(web_auth_store_password_configured(WEB_AUTH_ROLE_ADMINISTRATOR) == false &&
                   web_auth_store_password_configured(WEB_AUTH_ROLE_USER) == false,
               "both roles still read as not configured");
    TEST_CHECK(web_auth_store_pin_configured(WEB_AUTH_ROLE_ADMINISTRATOR) == false &&
                   web_auth_store_pin_configured(WEB_AUTH_ROLE_USER) == false,
               "both roles' LCD PINs still read as not configured");
}

// --- The WIRED gesture path: a real, non-null clear_credentials_fn --------
// Coordinator instruction: keep AUTH_RESET_CONFIRM_NOT_WIRED covered
// (test_auth_reset_gesture.c, unchanged) AND extend the negative cases to
// this wired path -- an aborted gesture must leave the stored credentials
// intact, not partially cleared.

static void seed_credentials_for_gesture_test(void)
{
    reset_all();
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_USER, "operator", "UserPassword1",
                                            SALT_A, false) == HAL_OK,
               "seed: user password configured");
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "AdminPass123",
                                            SALT_B, false) == HAL_OK,
               "seed: administrator password configured");
    web_auth_policy_t pol = {.web_enabled = true, .lcd_enabled = false,
                              .web_timeout_s = 300, .lcd_timeout_s = -1};
    TEST_CHECK(web_auth_store_set_policy(&pol) == HAL_OK, "seed: policy persisted");
}

static void assert_credentials_untouched(const char *why)
{
    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_ADMINISTRATOR, "AdminPass123") == true,
               why);
    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_USER, "UserPassword1") == true, why);
    web_auth_policy_t loaded_pol;
    TEST_CHECK(web_auth_store_load_policy(&loaded_pol) == WEB_AUTH_LOAD_OK, why);
    TEST_CHECK(loaded_pol.web_enabled == true, why);
}

static void test_wired_gesture_full_confirm_clears_administrator_only(void)
{
    TEST_SECTION("wired gesture -- a full, confirmed gesture clears the administrator "
                 "through the real store, user and policy untouched");
    seed_credentials_for_gesture_test();

    auth_reset_gesture_state_t s;
    auth_reset_gesture_reset(&s);
    s.clear_credentials_fn = web_auth_store_clear_for_physical_reset;

    auth_reset_gesture_on_corner_tap(&s, AUTH_RESET_CORNER_TOP_LEFT, 1000, true, false, false);
    auth_reset_gesture_on_corner_tap(&s, AUTH_RESET_CORNER_TOP_RIGHT, 1100, true, false, false);
    auth_reset_gesture_on_corner_tap(&s, AUTH_RESET_CORNER_BOTTOM_LEFT, 1200, true, false, false);
    auth_reset_gesture_tap_result_t r4 = auth_reset_gesture_on_corner_tap(
        &s, AUTH_RESET_CORNER_BOTTOM_RIGHT, 1300, true, false, false);
    TEST_CHECK(r4 == AUTH_RESET_TAP_ARMED, "full correct sequence arms");

    auth_reset_gesture_confirm_result_t cr = auth_reset_gesture_confirm(&s, 1400);
    TEST_CHECK(cr == AUTH_RESET_CONFIRM_OK, "confirm through the real wired store -- OK");

    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_ADMINISTRATOR, "AdminPass123") ==
                   false,
               "administrator's old password no longer verifies after a real confirmed reset");
    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_USER, "UserPassword1") == true,
               "user's password survives a real confirmed reset");
    web_auth_policy_t loaded_pol;
    TEST_CHECK(web_auth_store_load_policy(&loaded_pol) == WEB_AUTH_LOAD_OK,
               "policy still reads back OK (not erased) after a real confirmed reset");
    TEST_CHECK(loaded_pol.web_enabled == true,
               "policy is left exactly as seeded -- auth stays enabled, satisfying plan "
               "section 10's 'does not disable authentication' requirement");
}

static void test_wired_gesture_out_of_order_leaves_store_intact(void)
{
    TEST_SECTION("wired gesture -- an out-of-order tap aborts and never touches the real store");
    seed_credentials_for_gesture_test();

    auth_reset_gesture_state_t s;
    auth_reset_gesture_reset(&s);
    s.clear_credentials_fn = web_auth_store_clear_for_physical_reset;

    auth_reset_gesture_on_corner_tap(&s, AUTH_RESET_CORNER_TOP_LEFT, 1000, true, false, false);
    auth_reset_gesture_tap_result_t r2 = auth_reset_gesture_on_corner_tap(
        &s, AUTH_RESET_CORNER_BOTTOM_RIGHT, 1100, true, false, false);
    TEST_CHECK(r2 == AUTH_RESET_TAP_ABANDONED, "out-of-order tap abandons the sequence");
    TEST_CHECK(auth_reset_gesture_confirm(&s, 1200) == AUTH_RESET_CONFIRM_NOT_ARMED,
               "confirm after an abandoned sequence -- NOT_ARMED, the real seam is never called");

    assert_credentials_untouched(
        "an out-of-order tap must leave every real, wired credential and the policy intact");
}

static void test_wired_gesture_missing_corner_leaves_store_intact(void)
{
    TEST_SECTION("wired gesture -- a missing corner (only 3 of 4) never touches the real store");
    seed_credentials_for_gesture_test();

    auth_reset_gesture_state_t s;
    auth_reset_gesture_reset(&s);
    s.clear_credentials_fn = web_auth_store_clear_for_physical_reset;

    auth_reset_gesture_on_corner_tap(&s, AUTH_RESET_CORNER_TOP_LEFT, 1000, true, false, false);
    auth_reset_gesture_on_corner_tap(&s, AUTH_RESET_CORNER_TOP_RIGHT, 1100, true, false, false);
    auth_reset_gesture_on_corner_tap(&s, AUTH_RESET_CORNER_BOTTOM_LEFT, 1200, true, false, false);
    /* Never tap BOTTOM_RIGHT. */
    TEST_CHECK(!s.armed, "three of four taps -- never armed");
    TEST_CHECK(auth_reset_gesture_confirm(&s, 1300) == AUTH_RESET_CONFIRM_NOT_ARMED,
               "confirm with a missing corner -- NOT_ARMED");

    assert_credentials_untouched(
        "a missing corner must leave every real, wired credential and the policy intact");
}

static void test_wired_gesture_estop_released_mid_sequence_leaves_store_intact(void)
{
    TEST_SECTION("wired gesture -- E-stop released mid-sequence never touches the real store");
    seed_credentials_for_gesture_test();

    auth_reset_gesture_state_t s;
    auth_reset_gesture_reset(&s);
    s.clear_credentials_fn = web_auth_store_clear_for_physical_reset;

    auth_reset_gesture_on_corner_tap(&s, AUTH_RESET_CORNER_TOP_LEFT, 1000, true, false, false);
    auth_reset_gesture_on_corner_tap(&s, AUTH_RESET_CORNER_TOP_RIGHT, 1100, true, false, false);
    /* E-stop released before the third tap. */
    auth_reset_gesture_tap_result_t r = auth_reset_gesture_on_corner_tap(
        &s, AUTH_RESET_CORNER_BOTTOM_LEFT, 1200, false, false, false);
    TEST_CHECK(r == AUTH_RESET_TAP_IGNORED_PRECONDITIONS,
               "tap while E-stop released -- ignored, sequence abandoned");
    TEST_CHECK(auth_reset_gesture_confirm(&s, 1300) == AUTH_RESET_CONFIRM_NOT_ARMED,
               "confirm after E-stop was released mid-sequence -- NOT_ARMED");

    assert_credentials_untouched(
        "E-stop released mid-sequence must leave every real, wired credential and the "
        "policy intact");
}

static void test_wired_gesture_confirm_window_expired_leaves_store_intact(void)
{
    TEST_SECTION("wired gesture -- an expired confirm never touches the real store");
    seed_credentials_for_gesture_test();

    auth_reset_gesture_state_t s;
    auth_reset_gesture_reset(&s);
    s.clear_credentials_fn = web_auth_store_clear_for_physical_reset;

    auth_reset_gesture_on_corner_tap(&s, AUTH_RESET_CORNER_TOP_LEFT, 1000, true, false, false);
    auth_reset_gesture_on_corner_tap(&s, AUTH_RESET_CORNER_TOP_RIGHT, 1100, true, false, false);
    auth_reset_gesture_on_corner_tap(&s, AUTH_RESET_CORNER_BOTTOM_LEFT, 1200, true, false, false);
    auth_reset_gesture_tap_result_t r4 = auth_reset_gesture_on_corner_tap(
        &s, AUTH_RESET_CORNER_BOTTOM_RIGHT, 1300, true, false, false);
    TEST_CHECK(r4 == AUTH_RESET_TAP_ARMED, "full sequence arms");

    uint32_t too_late = 1300 + AUTH_RESET_GESTURE_CONFIRM_WINDOW_MS + 1;
    TEST_CHECK(auth_reset_gesture_confirm(&s, too_late) == AUTH_RESET_CONFIRM_EXPIRED,
               "confirm past the 30 s window -- EXPIRED, the real seam is never called");

    assert_credentials_untouched(
        "an expired confirm must leave every real, wired credential and the policy intact");
}

// --- REVIEW_FIXERS LOW-2: a wipe during the KDF must not be overwritten -----
static void hook_physical_reset_mid_kdf(void)
{
    (void)web_auth_store_clear_for_physical_reset();
}

static void hook_clear_all_mid_kdf(void)
{
    (void)web_auth_store_clear_all_credentials();
}

static void test_set_password_refuses_after_wipe_during_hash(void)
{
    TEST_SECTION("set_password: a credential wipe that runs while the KDF hashes is not overwritten");
    reset_all();
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "OldPassword12", SALT_A, false) == HAL_OK,
               "setup: admin password configured");

    g_psa_stub_mac_hook = hook_physical_reset_mid_kdf;
    hal_status_t st = web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "NewPassword34", SALT_B, false);
    g_psa_stub_mac_hook = 0;
    TEST_CHECK(st != HAL_OK, "set_password refuses when a physical reset ran during its hash");
    TEST_CHECK(!web_auth_store_password_configured(WEB_AUTH_ROLE_ADMINISTRATOR),
               "the reset stands: no administrator password was re-installed");
    TEST_CHECK(!web_auth_store_verify_password(WEB_AUTH_ROLE_ADMINISTRATOR, "NewPassword34"),
               "the new password does not verify");

    reset_all();
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "OldPassword12", SALT_A, false) == HAL_OK,
               "setup 2: admin password configured");
    g_psa_stub_mac_hook = hook_clear_all_mid_kdf;
    st = web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "NewPassword34", SALT_B, false);
    g_psa_stub_mac_hook = 0;
    TEST_CHECK(st != HAL_OK && !web_auth_store_password_configured(WEB_AUTH_ROLE_ADMINISTRATOR),
               "clear_all_credentials during the hash is not overwritten either");

    // No wipe in the window: still succeeds.
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "NewPassword34", SALT_B, false) == HAL_OK,
               "with no wipe in the window the set succeeds");
}

static web_auth_load_status_t s_rf2_09_seen;
static void hook_rf2_09_set_policy_at_lock(void)
{
    web_auth_policy_t p;
    s_rf2_09_seen = web_auth_store_load_policy(&p);
    web_auth_policy_t on = {.web_enabled = true, .lcd_enabled = true, .web_timeout_s = 900, .lcd_timeout_s = 900};
    (void)web_auth_store_set_policy(&on);
}

// RF2-09/RF3-06: the both-off pre-write is decided and written under cred_store_lock, after the
// KDF. A set_policy landing at the lock must find the policy untouched and must not be clobbered.
static void test_rf2_09_policy_decision_under_store_lock(void)
{
    TEST_SECTION("RF2-09/RF3-06: set_password policy pre-write runs under the store lock");
    reset_all();
    static const uint8_t salt[WEB_AUTH_SALT_LEN] = {1, 2, 3};
    s_rf2_09_seen = WEB_AUTH_LOAD_OK;
    g_web_auth_store_test_pre_lock_hook = hook_rf2_09_set_policy_at_lock;
    hal_status_t st = web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "password1", salt, false);
    g_web_auth_store_test_pre_lock_hook = NULL;
    web_auth_policy_t pol;
    TEST_CHECK(st == HAL_OK, "RF2-09: set_password succeeds");
    TEST_CHECK(s_rf2_09_seen == WEB_AUTH_LOAD_ABSENT, "RF2-09: no policy was written before the lock was taken");
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_OK && pol.web_enabled && pol.lcd_enabled &&
                   pol.web_timeout_s == 900,
               "RF2-09: the set_policy that landed first stands (not overwritten by the both-off pre-write)");
}

// REVIEW_ALL_FIXES L1/L2: a wipe that lands after the KDF but before the setter
// takes the store lock (the old unlocked check-then-write window) and a PIN
// set racing a wipe must both be refused.
static void test_setters_recheck_epoch_under_store_lock(void)
{
    TEST_SECTION("set_password/set_pin: wipe between KDF and write is refused (epoch re-checked under the lock)");
    reset_all();
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "OldPassword12", SALT_A, false) == HAL_OK,
               "setup: admin password configured");
    g_web_auth_store_test_pre_lock_hook = hook_clear_all_mid_kdf;
    hal_status_t st = web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "NewPassword34", SALT_B, false);
    g_web_auth_store_test_pre_lock_hook = NULL;
    TEST_CHECK(st != HAL_OK && !web_auth_store_password_configured(WEB_AUTH_ROLE_ADMINISTRATOR),
               "password: a wipe landing at the lock is not overwritten");

    reset_all();
    TEST_CHECK(web_auth_store_set_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "13579", SALT_A) == HAL_OK, "setup: pin set");
    g_psa_stub_mac_hook = hook_clear_all_mid_kdf;
    st = web_auth_store_set_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "24680", SALT_B);
    g_psa_stub_mac_hook = 0;
    TEST_CHECK(st != HAL_OK, "set_pin refuses when a wipe ran during its hash");
    TEST_CHECK(!web_auth_store_pin_configured(WEB_AUTH_ROLE_ADMINISTRATOR), "the wipe stands: no PIN re-installed");
    TEST_CHECK(!web_auth_store_verify_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "24680"), "the new PIN does not verify");

    reset_all();
    g_web_auth_store_test_pre_lock_hook = hook_clear_all_mid_kdf;
    st = web_auth_store_set_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "24680", SALT_B);
    g_web_auth_store_test_pre_lock_hook = NULL;
    TEST_CHECK(st != HAL_OK && !web_auth_store_pin_configured(WEB_AUTH_ROLE_ADMINISTRATOR),
               "pin: a wipe landing at the lock is not overwritten");

    reset_all();
    TEST_CHECK(web_auth_store_set_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "24680", SALT_B) == HAL_OK, "no wipe: PIN set succeeds");
    TEST_CHECK(s_cred_store_busy == 0u, "the store lock is released after every path");
}

// AZ-01: bootstrap_password may open only when the admin record was never
// written. Unreadable (bad CRC, version, read error) counts as configured.
static void test_az01_bootstrap_only_when_never_written(void)
{
    TEST_SECTION("AZ-01 admin record unreadable keeps bootstrap closed");
    reset_all();
    TEST_CHECK(!web_auth_store_admin_configured_or_unreadable(), "never written: bootstrap may open");

    web_auth_web_blob_t wblob;
    memset(&wblob, 0, sizeof(wblob));
    wblob.version = WEB_AUTH_STORE_VERSION;
    wblob.crc32 = web_blob_crc(&wblob) ^ 0xFFu; // bad CRC
    TEST_CHECK(set_blob_verified(WEB_AUTH_KEY_WEB, &wblob, sizeof(wblob)) == HAL_OK, "seed bad-CRC blob");
    TEST_CHECK(web_auth_store_admin_configured_or_unreadable(), "bad CRC counts as configured");

    wblob.version = WEB_AUTH_STORE_VERSION + 1;
    wblob.crc32 = web_blob_crc(&wblob);
    TEST_CHECK(set_blob_verified(WEB_AUTH_KEY_WEB, &wblob, sizeof(wblob)) == HAL_OK, "seed wrong-version blob");
    TEST_CHECK(web_auth_store_admin_configured_or_unreadable(), "wrong version counts as configured");

    reset_all();
    TEST_CHECK(fake_kv_script_next_open_status(WEB_AUTH_NAMESPACE, HAL_IO), "script open failure");
    TEST_CHECK(web_auth_store_admin_configured_or_unreadable(), "a read error counts as configured");
    web_auth_password_record_t rec;
    TEST_CHECK(fake_kv_script_next_open_status(WEB_AUTH_NAMESPACE, HAL_IO), "script open failure 2");
    TEST_CHECK(web_auth_store_load_password(WEB_AUTH_ROLE_ADMINISTRATOR, &rec) == WEB_AUTH_LOAD_UNREADABLE,
               "a read error loads UNREADABLE, not ABSENT");

    // FX-02: credential key lost while the ever-enabled marker is set: closed.
    reset_all();
    web_auth_policy_t pol = {.web_enabled = true, .lcd_enabled = false, .web_timeout_s = 600, .lcd_timeout_s = 600};
    TEST_CHECK(web_auth_store_set_policy(&pol) == HAL_OK, "FX-02 seed policy + marker");
    TEST_CHECK(web_auth_store_ever_enabled(), "FX-02 marker set");
    TEST_CHECK(web_auth_store_admin_configured_or_unreadable(), "FX-02 key not found + marker: counts as configured");
    // Physical reset on that board writes an unconfigured blob: bootstrap reachable again.
    TEST_CHECK(web_auth_store_clear_for_physical_reset(), "FX-02 physical reset ok");
    TEST_CHECK(!web_auth_store_admin_configured_or_unreadable(), "FX-02 physical reset reopens bootstrap");
}

// AZ-02: only not-found means absent for the policy and marker reads.
static void test_az02_read_errors_fail_closed(void)
{
    TEST_SECTION("AZ-02 transient NVS errors fail closed");
    reset_all();
    web_auth_policy_t pol;
    TEST_CHECK(fake_kv_script_next_open_status(WEB_AUTH_NAMESPACE, HAL_IO), "script open failure");
    TEST_CHECK(web_auth_store_ever_enabled(), "marker read error means ever-enabled (fail closed)");
    TEST_CHECK(fake_kv_script_next_open_status(WEB_AUTH_NAMESPACE, HAL_IO), "script open failure 2");
    web_auth_load_status_t st = web_auth_store_load_policy(&pol);
    TEST_CHECK(st == WEB_AUTH_LOAD_UNREADABLE, "policy read error loads UNREADABLE");
    TEST_CHECK(web_auth_policy_effective_enabled(st, pol.web_enabled), "auth stays on");
    TEST_CHECK(!web_auth_store_ever_enabled(), "genuinely absent marker still reads false");
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_ABSENT, "genuinely absent policy still ABSENT");
}

// F2-01 explicit-disable path (no PIN ever set) + F2-03 admin PIN clears latch + F2-05 gesture unlock.
static bool fs02_locked_and_bootstrap_open(void);
static void fs02_boot(void);
static void fs02_make_latched(void)
{
    fs02_boot();
    TEST_CHECK(!web_auth_store_storage_reset_evaluate(true), "fresh boot writes sentinel + mirror");
    TEST_CHECK(hal_kv_erase_partition(NULL) == HAL_OK, "erase nvs");
    TEST_CHECK(web_auth_store_storage_reset_evaluate(false), "latched");
}

/* LK-02: lock attempt #1 is set_password's own, #2 is the resolve's first set_policy (held by another writer for the
 * whole wait -> HAL_BUSY), #3 is the resolve's retry (lock free). Each hook arms the next. */
static void hook_lk02_free(void)
{
    s_cred_store_busy = 0u;
}
static void hook_lk02_hold(void)
{
    s_cred_store_busy = 1u;
    g_web_auth_store_test_pre_lock_hook = hook_lk02_free;
}
static void hook_lk02_first(void)
{
    g_web_auth_store_test_pre_lock_hook = hook_lk02_hold;
}

static void test_lk01_lk02_checked_setter(void)
{
    TEST_SECTION("LK-01: set_policy_checked evaluates the gate under the lock; LK-02: contention is HAL_BUSY and persists nothing");
    web_auth_policy_t on = {.web_enabled = true, .lcd_enabled = false, .web_timeout_s = 900, .lcd_timeout_s = -1};
    web_auth_policy_t stored;
    web_auth_policy_transition_t t;
    bool cw = false, cl = false;
    reset_all();
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "GoodPass123", SALT_A, false) == HAL_OK, "admin set");
    g_web_auth_store_test_pre_lock_hook = hook_clear_all_mid_kdf; /* wipe lands just before the lock */
    hal_status_t st = web_auth_store_set_policy_checked(&on, &t, &cw, &cl);
    g_web_auth_store_test_pre_lock_hook = NULL;
    TEST_CHECK(st == HAL_INVALID_ARG && t == WEB_AUTH_POLICY_TRANSITION_REFUSED_NO_WEB_CREDENTIAL, "LK-01: refused after the wipe");
    TEST_CHECK(web_auth_store_load_policy(&stored) != WEB_AUTH_LOAD_OK || !stored.web_enabled, "LK-01: no enabled policy written");
    TEST_CHECK(s_cred_store_busy == 0u, "LK-01: lock released");

    reset_all();
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "GoodPass123", SALT_A, false) == HAL_OK, "admin set");
    s_cred_store_busy = 1u;
    st = web_auth_store_set_policy_checked(&on, &t, &cw, &cl);
    s_cred_store_busy = 0u;
    TEST_CHECK(st == HAL_BUSY, "LK-02: contention -> HAL_BUSY");
    TEST_CHECK(web_auth_store_load_policy(&stored) != WEB_AUTH_LOAD_OK || !stored.web_enabled, "LK-02: busy persisted nothing");
    TEST_CHECK(web_auth_store_set_policy_checked(&on, &t, &cw, &cl) == HAL_OK && cw, "retry succeeds and reports the session-clear edge");
}

static void test_lk02_resolve_retries_on_busy(void)
{
    TEST_SECTION("LK-02: a busy set_policy during the storage-reset resolve is retried; the latch does not stay set");
    web_auth_policy_t pol;
    fs02_make_latched();
    TEST_CHECK(web_auth_store_storage_reset_latched(), "latched before the admin password");
    g_web_auth_store_test_pre_lock_hook = hook_lk02_first;
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "GoodPass123", SALT_A, false) == HAL_OK,
               "admin password set");
    g_web_auth_store_test_pre_lock_hook = NULL;
    TEST_CHECK(!web_auth_store_storage_reset_latched(), "LK-02: busy on the first policy write did not leave the latch set");
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_OK && pol.web_enabled, "LK-02: enabled policy persisted by the retry");
    TEST_CHECK(s_cred_store_busy == 0u, "LK-02: store lock free afterwards");
}

static void test_fs02_followups(void)
{
    TEST_SECTION("F2-01 explicit disable, F2-03 admin PIN clears latch, F2-05 gesture unlock");
    web_auth_policy_t pol;
    // F2-01: disabling the LCD lock explicitly (no PIN) ends pending.
    fs02_make_latched();
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "GoodPass123", SALT_A, false) == HAL_OK,
               "bootstrap");
    TEST_CHECK(web_auth_store_lcd_pin_pending(), "pending after bootstrap without PIN");
    web_auth_policy_t off = {.web_enabled = true, .lcd_enabled = false, .web_timeout_s = 600, .lcd_timeout_s = 600};
    TEST_CHECK(web_auth_store_set_policy(&off) == HAL_OK, "admin disables LCD lock");
    TEST_CHECK(!web_auth_store_lcd_pin_pending(), "pending cleared by explicit disable");

    // F2-03: admin LCD PIN (authenticated dispatch path) clears the latch.
    fs02_make_latched();
    TEST_CHECK(web_auth_store_storage_reset_latched(), "latched before PIN");
    TEST_CHECK(web_auth_store_set_pin(WEB_AUTH_ROLE_USER, "1234", SALT_A) == HAL_OK, "user PIN");
    TEST_CHECK(web_auth_store_storage_reset_latched(), "user PIN does not clear latch");
    TEST_CHECK(web_auth_store_set_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "5678", SALT_B) == HAL_OK, "admin PIN");
    TEST_CHECK(!web_auth_store_storage_reset_latched(), "F2-03: admin PIN clears latch");
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_OK && pol.web_enabled && pol.lcd_enabled,
               "F2-03: enabled policy persisted");
    TEST_CHECK(!web_auth_store_storage_reset_evaluate(true), "F2-03: next boot not a reset");

    // F2-05: physical reset gesture after recovery: admin unconfigured, bootstrap offered, then unlocked.
    fs02_make_latched();
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "GoodPass123", SALT_A, false) == HAL_OK,
               "bootstrap before gesture");
    TEST_CHECK(web_auth_store_clear_for_physical_reset(), "gesture clear");
    TEST_CHECK(fs02_locked_and_bootstrap_open(), "gesture: auth still on, bootstrap offered");
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_OK && pol.web_enabled, "gesture keeps policy");
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "NewPass12345", SALT_B, false) == HAL_OK,
               "bootstrap after gesture");
    TEST_CHECK(!fs02_locked_and_bootstrap_open(), "gesture: unlocked after bootstrap");
    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_ADMINISTRATOR, "NewPass12345"), "new admin logs in");
}

// FS-02: nvs auth storage lost on a board that was set up before.
static void fs02_boot(void)
{
    reset_all();
    TEST_CHECK(hal_kv_init_partition("wifi_nvs") == HAL_OK, "FS-02 wifi_nvs up");
}

static bool fs02_locked_and_bootstrap_open(void)
{
    web_auth_policy_t pol;
    web_auth_load_status_t st = web_auth_store_load_policy(&pol);
    bool enabled = web_auth_policy_effective_enabled(st, st == WEB_AUTH_LOAD_OK ? pol.web_enabled : false);
    bool admin = web_auth_store_admin_configured_or_unreadable();
    return enabled && !admin; // exactly web_auth_admin_bootstrap_needed(enabled, admin)
}

static void test_fs02_storage_reset(void)
{
    TEST_SECTION("FS-02 auto-erased nvs + kept Wi-Fi => locked, banner, readiness item");
    // Factory-fresh: no mirror, no auto-erase: unchanged behaviour (auth off, no bootstrap).
    fs02_boot();
    TEST_CHECK(!web_auth_store_storage_reset_evaluate(true), "fresh board (no flag, no mirror) is not a reset");
    TEST_CHECK(!web_auth_store_storage_reset_latched(), "fresh: not latched");
    TEST_CHECK(!fs02_locked_and_bootstrap_open(), "fresh: auth stays off, no bootstrap");
    TEST_CHECK(!readiness_auth_storage_item_listed(web_auth_store_storage_reset_latched(), web_auth_store_lcd_pin_pending()), "fresh: no readiness item");
    // That first boot recorded the sentinel in both partitions; a normal reboot stays fresh-open.
    TEST_CHECK(!web_auth_store_storage_reset_evaluate(true), "second normal boot: not a reset");

    // Auto-erase of nvs with Wi-Fi creds kept and no mirror (board predates FS-02).
    fs02_boot();
    fake_kv_script_mark_auto_erased(NULL);
    TEST_CHECK(web_auth_store_storage_reset_evaluate(true), "auto-erase + kept Wi-Fi => reset");
    TEST_CHECK(web_auth_store_storage_reset_latched(), "latched");
    TEST_CHECK(fs02_locked_and_bootstrap_open(), "locked (auth on) and bootstrap offered");
    TEST_CHECK(strstr(web_auth_store_storage_reset_banner_text(), "login storage was reset; set admin") != NULL,
               "banner text");
    TEST_CHECK(readiness_auth_storage_item_listed(true, false) && readiness_auth_storage_item_status(true, false) == READY_NOT_DONE,
               "readiness auth item is listed and not_done");
    // Auto-erase but no surviving setup: still fresh.
    fs02_boot();
    fake_kv_script_mark_auto_erased(NULL);
    TEST_CHECK(!web_auth_store_storage_reset_evaluate(false), "auto-erase without any kept setup is fresh");

    // Deliberate erase of nvs after FS-02 firmware ran: mirror in wifi_nvs proves prior setup.
    fs02_boot();
    TEST_CHECK(!web_auth_store_storage_reset_evaluate(true), "initial fresh boot writes sentinel + mirror");
    TEST_CHECK(hal_kv_erase_partition(NULL) == HAL_OK, "erase nvs (wifi_nvs kept)");
    TEST_CHECK(web_auth_store_storage_reset_evaluate(false), "mirror survives => reset, no flag needed");
    TEST_CHECK(fs02_locked_and_bootstrap_open(), "locked after deliberate erase");

    // Bootstrap unlocks: admin password set => policy persisted, latch cleared, survives reboot.
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "admin", "GoodPass123", SALT_A, false) == HAL_OK,
               "bootstrap admin password");
    TEST_CHECK(!web_auth_store_storage_reset_latched(), "latch cleared after admin set");
    web_auth_policy_t pol;
    TEST_CHECK(web_auth_store_load_policy(&pol) == WEB_AUTH_LOAD_OK && pol.web_enabled, "enabled policy persisted");
    // F2-01: the LCD lock stays ON after recovery (gated, no PIN), never silently open.
    TEST_CHECK(pol.lcd_enabled, "F2-01: recovered policy keeps LCD lock enabled");
    TEST_CHECK(web_auth_store_lcd_pin_pending(), "F2-01: LCD pin pending after recovery");
    TEST_CHECK(readiness_auth_storage_item_listed(web_auth_store_storage_reset_latched(), web_auth_store_lcd_pin_pending()) &&
                   readiness_auth_storage_item_status(false, web_auth_store_lcd_pin_pending()) == READY_NOT_DONE,
               "F2-01: readiness item stays listed while LCD pin pending");
    TEST_CHECK(strstr(web_auth_store_lcd_pin_pending_banner_text(), "LCD") != NULL, "F2-01: LCD banner text");
    TEST_CHECK(web_auth_store_lcd_pin_pending() == (!web_auth_store_pin_configured(WEB_AUTH_ROLE_ADMINISTRATOR)),
               "F2-01: pending iff no admin PIN");
    TEST_CHECK(!web_auth_store_storage_reset_evaluate(true) && web_auth_store_lcd_pin_pending(),
               "F2-01: pending survives reboot");
    TEST_CHECK(web_auth_store_set_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "5678", SALT_B) == HAL_OK, "set admin PIN");
    TEST_CHECK(!web_auth_store_lcd_pin_pending(), "F2-01: admin PIN ends pending");
    {
        web_auth_policy_t off = {.web_enabled = true, .lcd_enabled = false, .web_timeout_s = 600, .lcd_timeout_s = 600};
        TEST_CHECK(web_auth_store_set_pin(WEB_AUTH_ROLE_ADMINISTRATOR, "5678", SALT_B) == HAL_OK, "pin again");
        TEST_CHECK(web_auth_store_clear_policy_and_marker(), "clear policy for second pending case");
        TEST_CHECK(web_auth_store_set_policy(&off) == HAL_OK && !web_auth_store_lcd_pin_pending(),
                   "F2-01: explicit LCD lock disable ends pending");
    }
    TEST_CHECK(!fs02_locked_and_bootstrap_open(), "bootstrap no longer needed");
    TEST_CHECK(!web_auth_store_storage_reset_evaluate(true), "next boot: not a reset");
    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_ADMINISTRATOR, "GoodPass123"), "admin can log in");

    // F2-02: password committed but the policy write was cut: next boot finishes recovery.
    fs02_boot();
    TEST_CHECK(!web_auth_store_storage_reset_evaluate(true), "f2-02: initial fresh boot");
    TEST_CHECK(hal_kv_erase_partition(NULL) == HAL_OK, "f2-02: erase nvs");
    TEST_CHECK(web_auth_store_storage_reset_evaluate(false), "f2-02: reset latched");
    {
        web_auth_web_blob_t wb;
        memset(&wb, 0, sizeof(wb));
        wb.version = WEB_AUTH_STORE_VERSION;
        wb.roles[WEB_AUTH_ROLE_ADMINISTRATOR].configured = true;
        wb.crc32 = web_blob_crc(&wb);
        TEST_CHECK(set_blob_verified(WEB_AUTH_KEY_WEB, &wb, sizeof(wb)) == HAL_OK, "f2-02: password without policy");
    }
    TEST_CHECK(!web_auth_store_storage_reset_evaluate(false), "f2-02: reboot completes the cut recovery");
    TEST_CHECK(!web_auth_store_storage_reset_latched(), "f2-02: latch cleared");
    {
        web_auth_policy_t pol2;
        TEST_CHECK(web_auth_store_load_policy(&pol2) == WEB_AUTH_LOAD_OK && pol2.web_enabled,
                   "f2-02: policy enabled after self-heal");
    }
    TEST_CHECK(!web_auth_store_storage_reset_evaluate(false), "f2-02: stays healthy next boot");

    // AF-01: gesture blob (valid, admin unconfigured) must stay latched.
    // AF-02: corrupt blob and wrong-size blob must stay latched.
    for (int k = 0; k < 3; k++) {
        fs02_boot();
        TEST_CHECK(!web_auth_store_storage_reset_evaluate(true), "af: initial fresh boot");
        TEST_CHECK(hal_kv_erase_partition(NULL) == HAL_OK, "af: erase nvs");
        TEST_CHECK(web_auth_store_storage_reset_evaluate(false), "af: reset latched");
        web_auth_web_blob_t wb;
        memset(&wb, 0, sizeof(wb));
        wb.version = WEB_AUTH_STORE_VERSION;
        wb.crc32 = web_blob_crc(&wb);
        if (k == 1) {
            wb.roles[WEB_AUTH_ROLE_ADMINISTRATOR].configured = true; // configured but CRC now stale
        }
        size_t n = sizeof(wb);
        if (k == 2) {
            n = sizeof(wb) - 4;
        }
        TEST_CHECK(set_blob_verified(WEB_AUTH_KEY_WEB, &wb, n) == HAL_OK, "af: plant blob");
        TEST_CHECK(web_auth_store_storage_reset_evaluate(false), "af: unconfigured/corrupt blob stays latched");
        TEST_CHECK(web_auth_store_storage_reset_latched(), "af: latch held");
    }

    // Pre-FS-02 board with real auth data but no sentinel: healthy, not a reset.
    fs02_boot();
    web_auth_policy_t on = {.web_enabled = true, .lcd_enabled = false, .web_timeout_s = 600, .lcd_timeout_s = 600};
    TEST_CHECK(web_auth_store_set_policy(&on) == HAL_OK, "seed policy");
    fake_kv_script_mark_auto_erased(NULL);
    TEST_CHECK(!web_auth_store_storage_reset_evaluate(true), "existing policy without sentinel is not a reset");
    reset_all();
    (void)web_auth_store_storage_reset_evaluate(false);
}

int main(void)
{
    test_az01_bootstrap_only_when_never_written();
    test_fs02_storage_reset();
    test_fs02_followups();
    test_lk02_resolve_retries_on_busy();
    test_lk01_lk02_checked_setter();
    test_az02_read_errors_fail_closed();
    test_crc32_vector();
    test_crc32_old_stored_values();
    test_password_strength();
    test_pin_strength();
    test_hash_properties();
    test_hash_compute_pinned_vectors();
    test_set_verify_password();
    test_set_password_refuses_after_wipe_during_hash();
    test_setters_recheck_epoch_under_store_lock();
    test_rf2_09_policy_decision_under_store_lock();
    test_username_exactly_max_length();
    test_verify_password_timing_oracle_closed();
    test_set_verify_pin();
    test_set_password_stamps_the_web_iteration_count();
    test_au02_marker();
    test_policy_absent_is_off();
    test_policy_set_and_load();
    test_au02_provisioned_board_policy_loss_fails_closed();
    test_upgrade_path_unreadable_fails_closed();
    test_set_detects_lying_write();
    test_enable_gate_primitive();
    test_policy_check_transition();
    test_clear_for_physical_reset();
    test_clear_for_physical_reset_on_empty_store();
    test_clear_all_credentials();
    test_clear_all_credentials_on_empty_store();
    test_wired_gesture_full_confirm_clears_administrator_only();
    test_wired_gesture_out_of_order_leaves_store_intact();
    test_wired_gesture_missing_corner_leaves_store_intact();
    test_wired_gesture_estop_released_mid_sequence_leaves_store_intact();
    test_wired_gesture_confirm_window_expired_leaves_store_intact();

    fake_kv_reset_all();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
