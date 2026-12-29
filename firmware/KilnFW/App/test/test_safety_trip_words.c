// Host test for App/drivers/safety/safety_trip_words.h's safety_trip_words_cause_
// numbered() -- 2026-08-28 (ROADMAP.md M13, owner's scope change: "all
// faults... should come with... what was detected wrong", numbers not a
// generic sentence). Header-only (static inline), no seam to #include a .c
// for, so this file just includes the header directly and exercises it.
//
// Own, TWELFTH separate executable, same reasoning as test_board_temps.c
// above it: nothing else in this build needs safety_trip_words.h's
// dependencies (math.h/stdio.h/string.h only), so there is no collision risk
// to avoid, but keeping every *_prestart/board_temps-style single-purpose
// test its own exe is this test dir's established convention.
#include <math.h>
#include <stdio.h>
#include <string.h>

int g_test_failures = 0;
int g_test_count = 0;

#include "test_common.h"

#include "../drivers/safety/safety_trip_words.h"
#include "../drivers/common/json_escape_ctl.h"

/* AUDIT5 LOW-1: the cause text carries "<number>\x01C" (reading) / "<number>\x02C" (difference) markers and is rendered
 * in the board's selected unit where it is shown. The older checks below read the Celsius rendering, so they go
 * through this wrapper; the new unit checks call the real function and render both ways themselves. */
static const char *cause_c(uint8_t reason, float tc, float thr, const float cur[3], uint8_t age, char *buf, size_t n)
{
    (void)safety_trip_words_cause_numbered(reason, tc, thr, cur, age, buf, n);
    unit_text_render_inplace(buf, n, false);
    return buf;
}
#define safety_trip_words_cause_numbered cause_c

static void test_s1_overtemp_has_numbers(void)
{
    char buf[200];
    const float cur[3] = { NAN, NAN, NAN };
    const char *s = safety_trip_words_cause_numbered(1, 850.3f, 800.0f, cur, 255u, buf, sizeof(buf));
    TEST_CHECK(strstr(s, "850.3") != NULL, "S1 cause names the reached temperature");
    TEST_CHECK(strstr(s, "800.0") != NULL, "S1 cause names the ceiling it exceeded");
    // NEGATIVE CONTROL for the two checks above: prove they can fail. If the
    // numbers are swapped/dropped, strstr must NOT find them -- run inline
    // below with an obviously-wrong wanted string so a future accidental
    // "always true" check (e.g. strstr(s, "") which is never NULL) would be
    // caught by review, not silently pass.
    TEST_CHECK(strstr(s, "999.9") == NULL, "S1 cause does NOT invent an unrelated number");
}

static void test_s1_zone_decided_does_not_claim_chamber_reached(void)
{
    // Safety TC (12.8) below the 80.0 limit: a zone TC decided; must not say "Chamber reached".
    char buf[200];
    const float cur[3] = { NAN, NAN, NAN };
    const char *s = safety_trip_words_cause_numbered(1, 12.8f, 80.0f, cur, 255u, buf, sizeof(buf));
    TEST_CHECK(strstr(s, "Chamber reached") == NULL, "S1 zone-decided text does not claim chamber reached");
    TEST_CHECK(strstr(s, "An over-temp check tripped at the 80.0C limit") != NULL,
               "S1 zone-decided text names the limit");
    TEST_CHECK(strstr(s, "safety TC read 12.8C") != NULL, "S1 zone-decided text labels the J7 value");
    // Equal to the limit is not "above": same branch.
    s = safety_trip_words_cause_numbered(1, 80.0f, 80.0f, cur, 255u, buf, sizeof(buf));
    TEST_CHECK(strstr(s, "Chamber reached") == NULL, "S1 tc == limit takes the zone-decided branch");
    // Above the limit keeps the original wording.
    s = safety_trip_words_cause_numbered(1, 90.0f, 80.0f, cur, 255u, buf, sizeof(buf));
    TEST_CHECK(strcmp(s, "Chamber reached 90.0C, above the 80.0C over-temp limit.") == 0,
               "S1 tc above limit keeps the Chamber reached text");
}

static void test_s1_overtemp_falls_back_without_numbers(void)
{
    // NaN inputs (never-received TRIP_EVENT convention, safety_link.h) must
    // fall back to the honest generic sentence, not print "nan" or a
    // half-formatted string.
    char buf[200];
    const float cur[3] = { NAN, NAN, NAN };
    const char *s = safety_trip_words_cause_numbered(1, NAN, NAN, cur, 255u, buf, sizeof(buf));
    TEST_CHECK(strcmp(s, safety_trip_words_cause(1)) == 0,
               "S1 with NaN inputs falls back to the plain (unnumbered) cause verbatim");
    TEST_CHECK(strstr(s, "nan") == NULL && strstr(s, "NAN") == NULL,
               "fallback text never contains a literal nan/NAN");
}

static void test_s3_load_stuck_on_reports_current(void)
{
    char buf[200];
    const float cur[3] = { 12.34f, 0.01f, 0.02f };
    const char *s = safety_trip_words_cause_numbered(3, NAN, 2.0f, cur, 255u, buf, sizeof(buf));
    TEST_CHECK(strstr(s, "12.34") != NULL, "S3 cause names the offending channel's current");
    TEST_CHECK(strstr(s, "2.00") != NULL, "S3 cause names the present-current threshold");
}

static void test_s3_load_stuck_on_falls_back_on_nan_current(void)
{
    // P4-A (opus review, 2026-08-28): trip_current_a is a struct array
    // member at every real call site and can never be NULL, so the old
    // `trip_current_a != NULL` test was not a real gate -- an uncommissioned
    // current-sense channel (NAN, same sentinel convention as the other
    // fields) fell through to the numbered branch anyway and rendered
    // "nanA/nanA/nanA". This must now fall back to the plain cause instead.
    char buf[200];
    const float cur[3] = { NAN, 0.01f, 0.02f }; // ONE nan channel is enough
    const char *s = safety_trip_words_cause_numbered(3, NAN, 2.0f, cur, 255u, buf, sizeof(buf));
    TEST_CHECK(strcmp(s, safety_trip_words_cause(3)) == 0,
               "S3 with a NaN current channel falls back to the plain cause, not a nan sentence");
    TEST_CHECK(strstr(s, "nan") == NULL && strstr(s, "NAN") == NULL,
               "S3 fallback text never contains a literal nan/NAN");
}

static void test_s9_contactor_welded_reports_current(void)
{
    char buf[200];
    const float cur[3] = { 0.03f, 9.87f, 0.04f };
    const char *s = safety_trip_words_cause_numbered(10, NAN, NAN, cur, 255u, buf, sizeof(buf));
    TEST_CHECK(strstr(s, "9.87") != NULL, "S9 cause names the offending channel's current");
}

static void test_s9_contactor_welded_falls_back_on_nan_current(void)
{
    // Same NULL-can-never-fire gap as S3 above, for the S9/case-10 branch.
    char buf[200];
    const float cur[3] = { NAN, NAN, NAN };
    const char *s = safety_trip_words_cause_numbered(10, NAN, NAN, cur, 255u, buf, sizeof(buf));
    TEST_CHECK(strcmp(s, safety_trip_words_cause(10)) == 0,
               "S9 with NaN current falls back to the plain cause, not a nan sentence");
    TEST_CHECK(strstr(s, "nan") == NULL && strstr(s, "NAN") == NULL,
               "S9 fallback text never contains a literal nan/NAN");
}

static void test_reason4_test_trip_words(void)
{
    // SAFETY_TRIP_TEST (TEST_TRIP_PLAN.md): an operator-requested trip must read as one, never as a guard fault.
    TEST_CHECK(strstr(safety_trip_words_short(4), "TEST") != NULL, "reason 4 short label says TEST");
    TEST_CHECK(strstr(safety_trip_words_cause(4), "test trip") != NULL, "reason 4 cause says test trip");
    TEST_CHECK(strstr(safety_trip_words_cause(4), "No guard detected a fault") != NULL,
               "reason 4 cause says no guard fired");
    TEST_CHECK(strstr(safety_trip_words_remedy(4), "Clear the trip") != NULL, "reason 4 has its own remedy");
    TEST_CHECK(strcmp(safety_trip_words_cause(4), safety_trip_words_cause(0)) != 0,
               "reason 4 is not the unknown-reason fallback");
}

static void test_s6b_link_dead_reports_elapsed_time(void)
{
    char buf[200];
    const float cur[3] = { NAN, NAN, NAN };
    // 37 * 100ms = 3.7s
    const char *s = safety_trip_words_cause_numbered(7, NAN, NAN, cur, 37u, buf, sizeof(buf));
    TEST_CHECK(strstr(s, "3.7") != NULL, "S6b cause names the elapsed silence in seconds");
}

static void test_s6b_link_dead_falls_back_on_sentinel(void)
{
    // 255 is the "never captured" sentinel (safety_link.h convention) -- it
    // must NOT be printed as "25.5s", which is exactly what a naive /10.0
    // with no sentinel check would do.
    char buf[200];
    const float cur[3] = { NAN, NAN, NAN };
    const char *s = safety_trip_words_cause_numbered(7, NAN, NAN, cur, 255u, buf, sizeof(buf));
    TEST_CHECK(strcmp(s, safety_trip_words_cause(7)) == 0,
               "S6b with the 255 sentinel falls back to the plain cause, not a fake 25.5s");
    TEST_CHECK(strstr(s, "25.5") == NULL, "S6b never prints the sentinel misread as a real duration");
}

static void test_s12_enclosure_never_claims_wrong_sensor(void)
{
    // Deliberate design point from this function's own header comment:
    // trip_safety_tc_c is the SAFETY thermocouple, not the enclosure/CJ
    // sensor S12 actually trips on, so even with a valid tc_c this guard
    // must NOT print it as if it were the enclosure reading.
    char buf[200];
    const float cur[3] = { NAN, NAN, NAN };
    const char *s = safety_trip_words_cause_numbered(13, 123.4f, 60.0f, cur, 255u, buf, sizeof(buf));
    TEST_CHECK(strstr(s, "123.4") == NULL,
               "S12 cause never prints trip_safety_tc_c as though it were the enclosure reading");
    TEST_CHECK(strstr(s, "60.0") != NULL, "S12 cause still names the threshold it DOES have");
    TEST_CHECK(strstr(s, "does not currently carry") != NULL,
               "S12 cause states the missing-reading gap explicitly rather than staying silent");
}

static void test_unknown_reason_never_crashes(void)
{
    char buf[200];
    const float cur[3] = { NAN, NAN, NAN };
    const char *s = safety_trip_words_cause_numbered(99, 1.0f, 2.0f, cur, 5u, buf, sizeof(buf));
    TEST_CHECK(s != NULL && s[0] != '\0', "an unrecognised reason code still returns a real string");
}

static void test_buffer_always_terminated(void)
{
    // Tiny buffer: snprintf must truncate safely, never overrun.
    char buf[6];
    const float cur[3] = { 12.34f, 0.01f, 0.02f };
    const char *s = safety_trip_words_cause_numbered(1, 850.3f, 800.0f, cur, 255u, buf, sizeof(buf));
    TEST_CHECK(strlen(s) < sizeof(buf), "truncated output still fits within the given buffer");
    TEST_CHECK(buf[sizeof(buf) - 1] == '\0' || strlen(buf) < sizeof(buf) - 1,
               "buffer stays NUL-terminated even when the sentence is truncated");
}

// LINK_PROTOCOL.md Frame B (SAFETY_CMD_DIAG) warn_mask, per SaftyFW commit
// 7175078a: bit15 (S15, zone under-current/open-heater) is now a REAL
// per-guard warn bit -- previously always 0 (S15 did not decode a live
// condition on the Pico side yet). This pins that the ESP-side decode
// already understands it correctly: it is not a NEW addition to
// safety_warn_words_short() (S14/S15 were already in its bit table), but
// there was no host coverage proving bit15 actually resolves to the S15
// name rather than falling into the "unrecognised" branch -- this closes
// that gap.
static void test_warn_mask_bit15_decodes_to_s15(void)
{
    char buf[64];
    const char *s = safety_warn_words_short((uint16_t)(1u << 15), buf, sizeof(buf));
    TEST_CHECK(strstr(s, "S15") != NULL, "bit15 alone decodes to the S15 warn name");
    TEST_CHECK(strstr(s, "unrecognised") == NULL, "bit15 is NOT reported as an unrecognised bit");
}

static void test_warn_mask_bit14_decodes_to_s14(void)
{
    char buf[64];
    const char *s = safety_warn_words_short((uint16_t)(1u << 14), buf, sizeof(buf));
    TEST_CHECK(strstr(s, "S14") != NULL, "bit14 alone decodes to the S14 warn name");
}

static void test_warn_mask_bits_14_and_15_together(void)
{
    char buf[128];
    const char *s = safety_warn_words_short((uint16_t)((1u << 14) | (1u << 15)), buf, sizeof(buf));
    TEST_CHECK(strstr(s, "S14") != NULL, "both-bits mask still names S14");
    TEST_CHECK(strstr(s, "S15") != NULL, "both-bits mask still names S15");
}

static void test_warn_mask_zero_reports_none(void)
{
    char buf[16];
    const char *s = safety_warn_words_short(0u, buf, sizeof(buf));
    TEST_CHECK(strcmp(s, "none") == 0, "mask 0 reports \"none\", not an empty string or S-something");
}

// Negative test: an unrecognised bit (bit 11 has no assigned guard per
// LINK_PROTOCOL.md's table) must NOT be silently swallowed as "none" --
// proves the fallback branch is reachable, not vacuous.
static void test_warn_mask_unrecognised_bit_is_named_not_hidden(void)
{
    char buf[64];
    const char *s = safety_warn_words_short((uint16_t)(1u << 11), buf, sizeof(buf));
    TEST_CHECK(strstr(s, "unrecognised") != NULL,
               "an unassigned bit is reported as unrecognised, not silently dropped as \"none\"");
}

#undef safety_trip_words_cause_numbered
static void test_cause_follows_the_chosen_unit(void)
{
    char buf[320];
    const float cur[3] = { NAN, NAN, NAN };
    /* S1: both numbers are readings: +32 */
    (void)safety_trip_words_cause_numbered(1, 90.0f, 80.0f, cur, 255u, buf, sizeof(buf));
    unit_text_render_inplace(buf, sizeof(buf), true);
    TEST_CHECK(strcmp(buf, "Chamber reached 194.0F, above the 176.0F over-temp limit.") == 0, "F: S1 readings are converted with +32");
    (void)safety_trip_words_cause_numbered(1, 90.0f, 80.0f, cur, 255u, buf, sizeof(buf));
    unit_text_render_inplace(buf, sizeof(buf), false);
    TEST_CHECK(strcmp(buf, "Chamber reached 90.0C, above the 80.0C over-temp limit.") == 0, "C: unchanged text");
    /* S2: the threshold is an overshoot MARGIN (a difference): x1.8, never +32 */
    (void)safety_trip_words_cause_numbered(2, 120.0f, 50.0f, cur, 255u, buf, sizeof(buf));
    unit_text_render_inplace(buf, sizeof(buf), true);
    TEST_CHECK(strstr(buf, "reached 248.0F") != NULL && strstr(buf, "more than 90.0F above setpoint") != NULL,
               "F: S2 reading +32, margin x1.8 with no +32");
    /* S11 reading, S12 limit */
    (void)safety_trip_words_cause_numbered(12, 100.0f, 30.0f, cur, 255u, buf, sizeof(buf));
    unit_text_render_inplace(buf, sizeof(buf), true);
    TEST_CHECK(strstr(buf, "held at 212.0F") != NULL, "F: S11 frozen reading converted");
    (void)safety_trip_words_cause_numbered(13, NAN, 70.0f, cur, 255u, buf, sizeof(buf));
    unit_text_render_inplace(buf, sizeof(buf), true);
    TEST_CHECK(strstr(buf, "its 158.0F limit") != NULL, "F: S12 limit converted");
    TEST_CHECK(strchr(buf, '\x01') == NULL && strchr(buf, '\x02') == NULL, "no marker byte survives rendering");
}

static void test_unit_text_renderer_edges(void)
{
    char b[64];
    snprintf(b, sizeof(b), "rose %.2f" UT_DELTA "/min, at %.0f" UT_ABS " zone 2", 0.50, -10.0);
    unit_text_render_inplace(b, sizeof(b), true);
    TEST_CHECK(strcmp(b, "rose 0.90F/min, at 14F zone 2") == 0, "difference x1.8, reading +32, negative and decimals kept, plain numbers untouched");
    snprintf(b, sizeof(b), "rose %.2f" UT_DELTA "/min", 0.50);
    unit_text_render_inplace(b, sizeof(b), false);
    TEST_CHECK(strcmp(b, "rose 0.50C/min") == 0, "C: only the marker goes");
    /* no room for the longer F text: stays Celsius, never overruns */
    char tight[12];
    snprintf(tight, sizeof(tight), "%.1f" UT_ABS, 99.5);
    unit_text_render_inplace(tight, sizeof(tight), true);
    TEST_CHECK(strlen(tight) < sizeof(tight) && strchr(tight, '\x01') == NULL, "tight buffer: terminated, no marker left");
    char stray[16] = "12\x01 abc";
    unit_text_render_inplace(stray, sizeof(stray), true);
    TEST_CHECK(strcmp(stray, "12 abc") == 0, "a stray marker (cut text) is dropped, the number stays");
    char plain[16] = "S5 TC 1.5 x";
    unit_text_render_inplace(plain, sizeof(plain), true);
    TEST_CHECK(strcmp(plain, "S5 TC 1.5 x") == 0, "text with no marker is untouched");
    char out[64];
    snprintf(b, sizeof(b), "%.1f" UT_ABS, 100.0);
    unit_text_render(b, out, sizeof(out), true);
    TEST_CHECK(strcmp(out, "212.0F") == 0, "unit_text_render (copying form) agrees");
}

/* AUDIT5 LOW-1 exit rule: a JSON route is a machine exit. A marked text that reaches the escaper comes out as the
 * plain Celsius text of old, with no marker byte and no \u0001 escape. */
static void test_json_escape_drops_unit_markers(void)
{
    TEST_SECTION("kiln_json_escape_ctl -- unit markers never reach JSON");
    char out[128];
    kiln_json_escape_ctl("reached 1300.0" UT_ABS ", +5.5" UT_DELTA " over \"x\"", out, sizeof(out));
    TEST_CHECK(strcmp(out, "reached 1300.0C, +5.5C over \\\"x\\\"") == 0, "markers dropped, text and escapes unchanged");
    kiln_json_escape_ctl("a\x01" "b", out, sizeof(out));
    TEST_CHECK(strcmp(out, "a\\u0001b") == 0, "a control byte that is not a unit marker is still escaped");
}

/* WEBUNIT: unit_text_trim_cut (a hard cut of a marked text into a smaller field never leaves half a number). */
static void test_webunit_trim_cut(void)
{
    const char *full = "heating but rose only 0.50\x02" "C in 5.0min (need >=1.25\x02" "C)";
    for (size_t cap = 1; cap <= strlen(full) + 1; cap++) {
        char b[96];
        memset(b, 0, sizeof(b));
        strncpy(b, full, cap - 1);
        unit_text_trim_cut(b, full);
        size_t n = strlen(b);
        TEST_CHECK(strncmp(b, full, n) == 0, "webunit trim: still a prefix");
        if (n > 0 && n < strlen(full)) {
            const char *e = full + n;
            while ((*e >= '0' && *e <= '9') || *e == '.') e++;
            const int marked_next = (*e == '\x01' || *e == '\x02');
            TEST_CHECK(b[n - 1] != '\x02' && !(b[n - 1] >= '0' && b[n - 1] <= '9' && marked_next),
                       "webunit trim: never ends inside a marked number");
        }
    }
    char whole[96];
    strncpy(whole, full, sizeof(whole) - 1);
    whole[sizeof(whole) - 1] = '\0';
    unit_text_trim_cut(whole, full);
    TEST_CHECK(strcmp(whole, full) == 0, "webunit trim: an uncut text is untouched");
    /* the longest text through the web exit in both units: whole numbers or none, in a buffer one byte at a time */
    const char *longest = "1234.5\x01" "C differs from zone 3's 1234.5\x01" "C by 1234.5\x02" "C (>1234.5\x02" "C) for 3600s";
    char c_full[200], f_full[200];
    kiln_json_escape_ctl_mode(longest, c_full, sizeof(c_full), 0);
    kiln_json_escape_ctl_mode(longest, f_full, sizeof(f_full), 1);
    TEST_CHECK(strcmp(c_full, "1234.5C differs from zone 3's 1234.5C by 1234.5C (>1234.5C) for 3600s") == 0, "webunit: C rendering is the plain text");
    TEST_CHECK(strcmp(f_full, "2254.1F differs from zone 3's 2254.1F by 2222.1F (>2222.1F) for 3600s") == 0, "webunit: F rendering converts abs and delta");
    for (int u = 0; u < 2; u++) {
        const char *f = u ? f_full : c_full;
        for (size_t cap = 1; cap < strlen(f) + 2; cap++) {
            char o[200];
            kiln_json_escape_ctl_mode(longest, o, cap, u);
            size_t n = strlen(o);
            TEST_CHECK(n < cap && strncmp(o, f, n) == 0, "webunit: short buffer is a clean prefix");
            if (n > 0 && n < strlen(f) && o[n - 1] >= '0' && o[n - 1] <= '9' && n < 60)
                TEST_CHECK(!((f[n] >= '0' && f[n] <= '9') || f[n] == '.' || f[n] == 'C' || f[n] == 'F'), "webunit: no number cut in the middle");
        }
    }
}

int main(void)
{
    test_cause_follows_the_chosen_unit();
    test_unit_text_renderer_edges();
    test_json_escape_drops_unit_markers();
    test_webunit_trim_cut();
    TEST_SECTION("safety_trip_words_cause_numbered");

    test_s1_overtemp_has_numbers();
    test_s1_overtemp_falls_back_without_numbers();
    test_s1_zone_decided_does_not_claim_chamber_reached();
    test_s3_load_stuck_on_reports_current();
    test_s3_load_stuck_on_falls_back_on_nan_current();
    test_s9_contactor_welded_reports_current();
    test_s9_contactor_welded_falls_back_on_nan_current();
    test_reason4_test_trip_words();
    test_s6b_link_dead_reports_elapsed_time();
    test_s6b_link_dead_falls_back_on_sentinel();
    test_s12_enclosure_never_claims_wrong_sensor();
    test_unknown_reason_never_crashes();
    test_buffer_always_terminated();
    test_warn_mask_bit15_decodes_to_s15();
    test_warn_mask_bit14_decodes_to_s14();
    test_warn_mask_bits_14_and_15_together();
    test_warn_mask_zero_reports_none();
    test_warn_mask_unrecognised_bit_is_named_not_hidden();

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures > 0 ? 1 : 0;
}
