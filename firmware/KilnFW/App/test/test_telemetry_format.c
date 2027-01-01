// Host tests for App/drivers/persist/telemetry_format.c -- telemetry_format_firing()/
// telemetry_format_autotune(), the two pure line formatters telemetry_log.c
// emits over the debug UART (see that file's own doc comment for the
// dashboard_json.c-precedent reason these were split into their own no-
// FreeRTOS file). #includes telemetry_format.c directly, same convention as
// test_dashboard_json.c: exercises the REAL production function, not a
// reimplementation.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "../drivers/persist/telemetry_format.c"
#include "../drivers/persist/autotune_event_edge.h"
#include "../drivers/common/unit_text.h"

// Local mirror of telemetry_log.c's TELEMETRY_LOG_LINE_BUF (320) -- large
// enough to hold a real 3-zone/full-model line without truncating.
// telemetry_format.c itself has no such constant; that buffer is a task-
// file (telemetry_log.c) concern, not a formatter concern.
#define TELEMETRY_LOG_LINE_BUF_TEST 320

// ---------------------------------------------------------------------------
// telemetry_format_firing()
// ---------------------------------------------------------------------------

static void fill_firing_status(profile_exec_status_t *st)
{
    memset(st, 0, sizeof(*st));
    st->state = PROFILE_EXEC_RUNNING;
    st->profile_id = 7;
    st->segment_index = 2;
    st->dwelling = false;
    st->target_c = 845.5f;
    st->total_elapsed_s = 1234;

    st->zones[0].active = true;
    st->zones[0].actual_c = 840.7f;
    st->zones[0].actual_valid = true;
    st->zones[0].duty = 0.625f;
    st->zones[0].ff_hold_used_matrix = true;
    st->zones[0].ff_hold_infeasible = false;

    st->zones[1].active = true;
    st->zones[1].actual_c = 0.0f;
    st->zones[1].actual_valid = false; /* invalid reading -- guard case */
    st->zones[1].duty = 0.0f;

    st->zones[2].active = false; /* not participating in this run -- must be skipped */
    st->zones[2].actual_c = 999.0f; /* poison value: must never appear in the line */
}

static void test_firing_well_formed(void)
{
    TEST_SECTION("telemetry_format_firing() -- well-formed line, 3-zone status (one inactive, one invalid)");

    profile_exec_status_t st;
    fill_firing_status(&st);

    char out[TELEMETRY_LOG_LINE_BUF_TEST];
    int n = telemetry_format_firing(&st, out, sizeof(out));

    TEST_CHECK(n > 0, "positive length returned");
    TEST_CHECK((size_t)n == strlen(out), "returned length matches actual written length (no truncation)");
    TEST_CHECK(strstr(out, "KTEL1 FIRE") != NULL, "starts with the schema-versioned FIRE tag");
    TEST_CHECK(strstr(out, "t=1234") != NULL, "elapsed time present");
    TEST_CHECK(strstr(out, "pid=7") != NULL, "profile id present");
    TEST_CHECK(strstr(out, "seg=2") != NULL, "segment index present");
    TEST_CHECK(strstr(out, "dwell=0") != NULL, "dwelling flag present");
    TEST_CHECK(strstr(out, "tgt=845.50") != NULL, "ramped target (not a segment endpoint) present");

    // Zone 0: valid reading -- error is actual - target = 840.70 - 845.50 = -4.80
    TEST_CHECK(strstr(out, "z0_c=840.70") != NULL, "zone 0 actual_c present");
    TEST_CHECK(strstr(out, "z0_v=1") != NULL, "zone 0 actual_valid=1");
    TEST_CHECK(strstr(out, "z0_e=-4.80") != NULL, "zone 0 error computed as actual - target");
    TEST_CHECK(strstr(out, "z0_d=0.625") != NULL, "zone 0 duty present");
    TEST_CHECK(strstr(out, "z0_fm=1") != NULL, "zone 0 ff_hold_used_matrix present");
    TEST_CHECK(strstr(out, "z0_fi=0") != NULL, "zone 0 ff_hold_infeasible present");

    // Zone 1: invalid reading -- error must read as 0, not a stale/garbage
    // actual_c, and actual_valid must say so.
    TEST_CHECK(strstr(out, "z1_v=0") != NULL, "zone 1 actual_valid=0 (invalid reading)");
    TEST_CHECK(strstr(out, "z1_e=0.00") != NULL, "zone 1 error reads 0.00 when the reading is invalid, not a bogus delta");

    // Zone 2 is !active and must be skipped entirely -- its poison value
    // (999.0) must never appear anywhere in the line.
    TEST_CHECK(strstr(out, "z2_") == NULL, "inactive zone 2 is skipped entirely");
    TEST_CHECK(strstr(out, "999.0") == NULL, "inactive zone's poison actual_c never leaks into the line");
}

static void test_firing_all_invalid(void)
{
    TEST_SECTION("telemetry_format_firing() -- every active zone's reading invalid");

    profile_exec_status_t st;
    memset(&st, 0, sizeof(st));
    st.state = PROFILE_EXEC_RUNNING;
    st.target_c = 500.0f;
    st.zones[0].active = true;
    st.zones[0].actual_valid = false;

    char out[TELEMETRY_LOG_LINE_BUF_TEST];
    int n = telemetry_format_firing(&st, out, sizeof(out));

    TEST_CHECK(n > 0, "still produces a line (header + the one zone) even with no valid reading");
    TEST_CHECK(strstr(out, "z0_v=0") != NULL, "zone 0 reported invalid");
    TEST_CHECK(strstr(out, "z0_c=0.00") != NULL, "zone 0 actual_c reads 0.00, not a NaN/garbage value, when invalid");
}

// ---------------------------------------------------------------------------
// telemetry_format_autotune()
// ---------------------------------------------------------------------------

static void test_autotune_stepping(void)
{
    TEST_SECTION("telemetry_format_autotune() -- in progress, no model yet (in-progress line)");

    autotune_engine_status_t st;
    memset(&st, 0, sizeof(st));
    st.state = AUTOTUNE_ENGINE_ALLZONES;
    st.method = AUTOTUNE_METHOD_ALLZONES;
    st.zone_index = 1;
    st.elapsed_s = 620;
    st.sample_count = 62;
    st.actual_c = 612.3f;
    st.actual_valid = true;
    st.duty = 0.5f;

    char out[TELEMETRY_LOG_LINE_BUF_TEST];
    int n = telemetry_format_autotune(&st, out, sizeof(out));

    TEST_CHECK(n > 0, "positive length returned");
    TEST_CHECK((size_t)n == strlen(out), "returned length matches actual written length");
    TEST_CHECK(strstr(out, "KTEL1 TUNE") != NULL, "starts with the schema-versioned TUNE tag");
    TEST_CHECK(strstr(out, "zone=1") != NULL, "zone index present");
    TEST_CHECK(strstr(out, "n=62") != NULL, "sample_count present");
    TEST_CHECK(strstr(out, "c=612.30") != NULL, "actual_c present");
    TEST_CHECK(strstr(out, "duty=0.500") != NULL, "commanded duty present");
    // No model fields on an in-progress line -- DONE-only content must be absent.
    TEST_CHECK(strstr(out, "k=") == NULL, "no fitted-model fields while the run is in progress");
}

static void test_autotune_done_step_model(void)
{
    TEST_SECTION("telemetry_format_autotune() -- DONE, STEP method, full fitted model + proposed gains");

    autotune_engine_status_t st;
    memset(&st, 0, sizeof(st));
    st.state = AUTOTUNE_ENGINE_DONE;
    st.method = AUTOTUNE_METHOD_STEP;
    st.zone_index = 0;
    st.elapsed_s = 910;
    st.sample_count = 91;
    st.actual_c = 705.0f;
    st.actual_valid = true;
    st.duty = 0.5f;
    st.step_ambient_c = 22.5f;

    st.model.valid = true;
    st.model.k_gain_c_per_duty = 812.3456f;
    st.model.tau_s = 1420.5f;
    st.model.dead_time_s = 38.2f;
    st.model.baseline_c = 400.0f;
    st.model.final_c = 705.0f;
    st.model.raw_rise_c = 305.0f;
    st.model.rise_inf_c = 320.0f;
    st.model.settled = true;
    st.model.tau_consistent_with_gain = true;
    st.model.extrapolation_converged = false;

    st.proposed_gains.kp = 0.0123f;
    st.proposed_gains.ki = 0.0004f;
    st.proposed_gains.kd = 1.5f;
    st.proposed_gains.rule = AUTOTUNE_RULE_SIMC;
    st.proposed_gains.refusal = AUTOTUNE_REFUSAL_OK;

    char out[TELEMETRY_LOG_LINE_BUF_TEST];
    int n = telemetry_format_autotune(&st, out, sizeof(out));

    TEST_CHECK(n > 0, "positive length returned");
    TEST_CHECK((size_t)n == strlen(out), "returned length matches actual written length (no truncation)");
    TEST_CHECK(strstr(out, "k=812.3456") != NULL, "k_gain_c_per_duty present at full precision");
    TEST_CHECK(strstr(out, "tau=1420.5") != NULL, "tau_s present");
    TEST_CHECK(strstr(out, "l=38.2") != NULL, "dead_time_s present");
    TEST_CHECK(strstr(out, "amb=22.50") != NULL, "step_ambient_c present (cold-junction reference, distinct from baseline_c)");
    TEST_CHECK(strstr(out, "settled=1") != NULL, "settled flag present");
    TEST_CHECK(strstr(out, "tauok=1") != NULL, "tau_consistent_with_gain present");
    TEST_CHECK(strstr(out, "conv=0") != NULL, "extrapolation_converged present and correctly false here");
    TEST_CHECK(strstr(out, "kp=0.0123") != NULL, "proposed kp present");
    TEST_CHECK(strstr(out, "reason=") == NULL, "no abort reason on a DONE (not ABORTED) line");
}

static void test_autotune_aborted_sanitizes_reason(void)
{
    TEST_SECTION("telemetry_format_autotune() -- ABORTED, abort_reason sanitized against embedded spaces/quotes/'='");

    autotune_engine_status_t st;
    memset(&st, 0, sizeof(st));
    st.state = AUTOTUNE_ENGINE_ABORTED;
    st.method = AUTOTUNE_METHOD_STEP;
    strncpy(st.abort_reason, "guard 6 tripped: sensor=\"open\" T=999", sizeof(st.abort_reason) - 1);

    char out[TELEMETRY_LOG_LINE_BUF_TEST];
    int n = telemetry_format_autotune(&st, out, sizeof(out));

    TEST_CHECK(n > 0, "positive length returned");
    const char *reason_kv = strstr(out, "reason=");
    TEST_CHECK(reason_kv != NULL, "reason= key present for an ABORTED line");
    if (reason_kv != NULL) {
        // Everything after "reason=" to end of line must contain no raw
        // space/tab/'='/'"' -- a naive whitespace-split parser must be able
        // to treat this as exactly one token.
        const char *p = reason_kv + strlen("reason=");
        bool clean = true;
        for (; *p != '\0'; p++) {
            if (*p == ' ' || *p == '\t' || *p == '"' || *p == '=') {
                clean = false;
                break;
            }
        }
        TEST_CHECK(clean, "sanitized reason contains no raw space/tab/quote/'=' that would break key=value parsing");
    }
}

static void test_autotune_aborted_reason_is_plain_celsius(void)
{
    TEST_SECTION("telemetry_format_autotune() -- a guard text with unit markers leaves as plain Celsius, no marker byte");

    autotune_engine_status_t st;
    memset(&st, 0, sizeof(st));
    st.state = AUTOTUNE_ENGINE_ABORTED;
    st.method = AUTOTUNE_METHOD_ALLZONES;
    snprintf(st.abort_reason, sizeof(st.abort_reason), "zone 1 over limit: 1400.0" UT_ABS ", rate 0.90" UT_DELTA "/min");

    char out[TELEMETRY_LOG_LINE_BUF_TEST];
    (void)telemetry_format_autotune(&st, out, sizeof(out));
    TEST_CHECK(strstr(out, "reason=zone_1_over_limit:_1400.0C,_rate_0.90C/min") != NULL, "the numbers stay Celsius with their C");
    TEST_CHECK(strchr(out, '\x01') == NULL && strchr(out, '\x02') == NULL, "no marker byte in the line");
}

// ---------------------------------------------------------------------------
// Buffer-overflow safety, negative-tested (repo rule: "prove a new check can
// fail"). Both formatters are exercised against buffers far smaller than a
// real line needs: correct behavior is "truncate safely, NUL-terminate,
// never write past cap-1, and report via the snprintf-style return value
// that this was truncated (return >= cap)". Deliberately undersized down to
// cap==1 and cap==0, the two edges most likely to be gotten wrong.
// ---------------------------------------------------------------------------

// Canary bytes past the nominal buffer end -- if either formatter ever
// writes past `cap`, this sentinel (never itself explicitly written by
// production code) is what a real overflow would clobber, making the test
// fail even on a build where the OS happens not to fault on the stray
// write.
#define CANARY 0x5A

static void test_firing_undersized_buffer_never_overflows(void)
{
    TEST_SECTION("telemetry_format_firing() -- deliberately undersized buffer never overflows");

    profile_exec_status_t st;
    fill_firing_status(&st);

    for (size_t cap = 0; cap <= 8; cap++) {
        char buf[16];
        memset(buf, CANARY, sizeof(buf));
        int n = telemetry_format_firing(&st, buf, cap);

        // Real full-line length must be far bigger than any cap tested here.
        TEST_CHECK((size_t)n > cap || cap == 0, "return value signals truncation (n >= cap) for an undersized buffer");

        if (cap > 0) {
            // NUL-terminated somewhere within [0, cap-1].
            bool terminated = false;
            for (size_t i = 0; i < cap; i++) {
                if (buf[i] == '\0') {
                    terminated = true;
                    break;
                }
            }
            TEST_CHECK(terminated, "buffer is NUL-terminated within [0, cap) even when truncated");
        }
        // Nothing beyond byte index `cap` may ever have been touched --
        // every canary byte from cap onward must be untouched.
        bool canaries_intact = true;
        for (size_t i = cap; i < sizeof(buf); i++) {
            if ((unsigned char)buf[i] != CANARY) {
                canaries_intact = false;
                break;
            }
        }
        TEST_CHECK(canaries_intact, "no byte at or past cap was ever written (no overflow)");
    }
}

static void test_autotune_undersized_buffer_never_overflows(void)
{
    TEST_SECTION("telemetry_format_autotune() -- deliberately undersized buffer never overflows (DONE, longest shape)");

    autotune_engine_status_t st;
    memset(&st, 0, sizeof(st));
    st.state = AUTOTUNE_ENGINE_DONE;
    st.method = AUTOTUNE_METHOD_STEP;
    st.model.valid = true;
    st.model.k_gain_c_per_duty = 812.3456f;
    st.model.tau_s = 1420.5f;
    st.model.dead_time_s = 38.2f;

    for (size_t cap = 0; cap <= 10; cap++) {
        char buf[16];
        memset(buf, CANARY, sizeof(buf));
        int n = telemetry_format_autotune(&st, buf, cap);

        TEST_CHECK((size_t)n > cap || cap == 0, "return value signals truncation (n >= cap) for an undersized buffer");

        if (cap > 0) {
            bool terminated = false;
            for (size_t i = 0; i < cap; i++) {
                if (buf[i] == '\0') {
                    terminated = true;
                    break;
                }
            }
            TEST_CHECK(terminated, "buffer is NUL-terminated within [0, cap) even when truncated");
        }
        bool canaries_intact = true;
        for (size_t i = cap; i < sizeof(buf); i++) {
            if ((unsigned char)buf[i] != CANARY) {
                canaries_intact = false;
                break;
            }
        }
        TEST_CHECK(canaries_intact, "no byte at or past cap was ever written (no overflow)");
    }
}

// ---------------------------------------------------------------------------
// PID_EXPANSION_PLAN.md sec 7.1/7.4: telemetry_ramp_lag_encode_rate_byte()/
// telemetry_ramp_lag_event_for_transition() -- the EVENT_CODE_FIRING_RAMP_
// LAG_STARTED/CLEARED note encoding and edge detector, split into this
// already-host-tested file for the same reason telemetry_format_firing()
// above was (telemetry_log.c itself needs FreeRTOS/ESP_LOGI).

static void test_encode_rate_byte_never_produces_zero(void)
{
    TEST_SECTION("telemetry_ramp_lag_encode_rate_byte() -- must never return 0 "
                 "(event_log_emit()'s strncpy() would truncate the note on an embedded NUL)");
    TEST_CHECK(telemetry_ramp_lag_encode_rate_byte(0.0f) == 128, "0 C/hr encodes to the +128 offset midpoint");
    TEST_CHECK(telemetry_ramp_lag_encode_rate_byte(-128.0f) != 0,
              "the exact value that WOULD raw-encode to 0 (-128 + 128) must be clamped away from it");
    TEST_CHECK(telemetry_ramp_lag_encode_rate_byte(-128.0f) == 2, "clamped to -126, encodes to 2");
    TEST_CHECK(telemetry_ramp_lag_encode_rate_byte(9999.0f) == 254, "large positive rate clamps to 126 -> 254");
    TEST_CHECK(telemetry_ramp_lag_encode_rate_byte(-9999.0f) == 2, "large negative rate clamps to -126 -> 2");
    TEST_CHECK(telemetry_ramp_lag_encode_rate_byte(50.4f) == 178, "rounds to nearest whole degree before offsetting");
}

static void test_lag_event_no_edge_returns_none(void)
{
    TEST_SECTION("telemetry_ramp_lag_event_for_transition() -- prev==cur is never an event");
    int32_t arg = -1;
    uint8_t note[EVENT_LOG_NOTE_LEN];
    memset(note, 0xAA, sizeof(note));
    int code = telemetry_ramp_lag_event_for_transition(false, false, 200.0f, 10.0f, 8.0f, 0.0f, 0.0f, 0.0f,
                                                        &arg, note);
    TEST_CHECK(code == -1, "sustained false->false must not be an event");
    code = telemetry_ramp_lag_event_for_transition(true, true, 200.0f, 10.0f, 8.0f, 30.0f, 10.0f, 8.0f,
                                                    &arg, note);
    TEST_CHECK(code == -1, "sustained true->true must not be an event");
}

static void test_lag_event_started_uses_current_fields(void)
{
    TEST_SECTION("telemetry_ramp_lag_event_for_transition() -- rising edge (STARTED) reports the "
                 "CURRENT tick's temperature and rates, arg = actual_c*100");
    int32_t arg = 0;
    uint8_t note[EVENT_LOG_NOTE_LEN];
    memset(note, 0xAA, sizeof(note));
    int code = telemetry_ramp_lag_event_for_transition(false, true, 312.5f, 60.0f, 12.0f,
                                                        /*prev_held_s*/ 0.0f, /*prev_commanded*/ 0.0f,
                                                        /*prev_achieved*/ 0.0f, &arg, note);
    TEST_CHECK(code == EVENT_CODE_FIRING_RAMP_LAG_STARTED, "rising edge must report STARTED");
    TEST_CHECK(arg == 31250, "arg must be actual_c*100 rounded (312.5 -> 31250)");
    TEST_CHECK(note[0] == telemetry_ramp_lag_encode_rate_byte(60.0f), "note[0] must be the CURRENT commanded rate");
    TEST_CHECK(note[1] == telemetry_ramp_lag_encode_rate_byte(12.0f), "note[1] must be the CURRENT achieved rate");
}

static void test_lag_event_cleared_uses_remembered_prev_fields(void)
{
    TEST_SECTION("telemetry_ramp_lag_event_for_transition() -- falling edge (CLEARED) reports the "
                 "CALLER-REMEMBERED previous fields, NOT the current (already-reset-to-0) ones -- "
                 "this is the bug this function's own doc comment exists to prevent");
    int32_t arg = 0;
    uint8_t note[EVENT_LOG_NOTE_LEN];
    memset(note, 0xAA, sizeof(note));
    /* Current-tick fields are 0/0 (as profile_exec_zone_status_t genuinely
     * reads the instant ramp_lag_sustained clears) -- only the prev_*
     * arguments carry real numbers. */
    int code = telemetry_ramp_lag_event_for_transition(true, false, 305.0f, /*cur_commanded*/ 0.0f,
                                                        /*cur_achieved*/ 0.0f, /*prev_held_s*/ 145.0f,
                                                        /*prev_commanded*/ 60.0f, /*prev_achieved*/ 22.0f,
                                                        &arg, note);
    TEST_CHECK(code == EVENT_CODE_FIRING_RAMP_LAG_CLEARED, "falling edge must report CLEARED");
    TEST_CHECK(arg == 145, "arg must be the remembered held duration, not 0");
    TEST_CHECK(note[0] == telemetry_ramp_lag_encode_rate_byte(60.0f),
              "note[0] must be the REMEMBERED commanded rate (60), not the current-tick 0");
    TEST_CHECK(note[1] == telemetry_ramp_lag_encode_rate_byte(22.0f),
              "note[1] must be the REMEMBERED achieved rate (22), not the current-tick 0");
}

static void test_firing_event_allowed_for_autotune_run(void)
{
    TEST_SECTION("E3h: an autotune run (profile id 0xFF) logs no firing STARTED/DONE/PAUSED/RESUMED, but FAULTED is kept");
    TEST_CHECK(!telemetry_firing_event_allowed(EVENT_CODE_FIRING_STARTED, 0xFF), "STARTED suppressed");
    TEST_CHECK(!telemetry_firing_event_allowed(EVENT_CODE_FIRING_DONE, 0xFF), "DONE suppressed");
    TEST_CHECK(!telemetry_firing_event_allowed(EVENT_CODE_FIRING_PAUSED, 0xFF), "PAUSED suppressed");
    TEST_CHECK(!telemetry_firing_event_allowed(EVENT_CODE_FIRING_RESUMED, 0xFF), "RESUMED suppressed");
    TEST_CHECK(telemetry_firing_event_allowed(EVENT_CODE_FIRING_FAULTED, 0xFF), "FAULTED is still logged during an autotune run");
    TEST_CHECK(telemetry_firing_event_allowed(EVENT_CODE_FIRING_STARTED, 0) &&
                   telemetry_firing_event_allowed(EVENT_CODE_FIRING_DONE, 3),
               "a normal firing logs everything");
}

// finshort2: the event note of a drift end (the only persistent record that a guard ended the firing).
static void test_drift_end_note(void)
{
    char n[EVENT_LOG_NOTE_LEN];
    TEST_SECTION("finshort2: drift end note");
    (void)telemetry_format_drift_end_note(n, sizeof(n), NULL, 3);
    TEST_CHECK(strcmp(n, "g4 short z3") == 0, "no existing note: g4 short z3");
    (void)telemetry_format_drift_end_note(n, sizeof(n), "", 1);
    TEST_CHECK(strcmp(n, "g4 short z1") == 0, "empty existing note: g4 note alone");
    (void)telemetry_format_drift_end_note(n, sizeof(n), "dwc=120s", 3);
    TEST_CHECK(strcmp(n, "g4 short z3") == 0, "existing dwc= note too long to append: the g4 note wins (it is the record that a guard ended the run)");
    char big[64];
    (void)telemetry_format_drift_end_note(big, sizeof(big), "dwc=9s", 2);
    TEST_CHECK(strcmp(big, "dwc=9s g4 short z2") == 0, "with room both are kept, dwc= first");
    strcpy(n, "dwc=5s");
    (void)telemetry_format_drift_end_note(n, sizeof(n), n, 2);
    TEST_CHECK(strcmp(n, "g4 short z2") == 0, "aliased in/out is safe");
    char tiny[5];
    size_t l = telemetry_format_drift_end_note(tiny, sizeof(tiny), NULL, 2);
    TEST_CHECK(l == 4 && tiny[4] == '\0', "a tiny buffer is truncated and terminated");
    TEST_CHECK(telemetry_format_drift_end_note(tiny, 0, NULL, 2) == 0, "cap 0 writes nothing");
}

// STALLEND: the event note of a stalled ramp that had the heat work of its cone ("hwend z<n>"), same append rule as the plateau note.
static void test_heatwork_end_note(void)
{
    char n[EVENT_LOG_NOTE_LEN];
    TEST_SECTION("STALLEND: heat-work end note");
    (void)telemetry_format_heatwork_end_note(n, sizeof(n), NULL, 2);
    TEST_CHECK(strcmp(n, "hwend z2") == 0, "no existing note: hwend z2");
    char big[64];
    (void)telemetry_format_heatwork_end_note(big, sizeof(big), "dwc=9s", 1);
    TEST_CHECK(strcmp(big, "dwc=9s hwend z1") == 0, "with room both are kept, dwc= first");
    strcpy(n, "dwc=5s");
    (void)telemetry_format_heatwork_end_note(n, sizeof(n), n, 2);
    TEST_CHECK(n[0] != '\0' && strstr(n, "hwend z2") != NULL, "aliased in/out is safe");
    char tiny[5];
    TEST_CHECK(telemetry_format_heatwork_end_note(tiny, sizeof(tiny), NULL, 2) == 4 && tiny[4] == '\0', "a tiny buffer is truncated and terminated");
    TEST_CHECK(telemetry_format_heatwork_end_note(tiny, 0, NULL, 2) == 0, "cap 0 writes nothing");
    /* LEADBACK M2: the shared form carries the tags of the 0.30 cone end and the 12 h end */
    (void)telemetry_format_end_note(n, sizeof(n), NULL, "hwcap", 3);
    TEST_CHECK(strcmp(n, "hwcap z3") == 0, "LEADBACK: the 0.30 cone end note is hwcap z3");
    (void)telemetry_format_end_note(big, sizeof(big), "dwc=9s", "slow", 1);
    TEST_CHECK(strcmp(big, "dwc=9s slow z1") == 0, "LEADBACK: the 12 h end note is slow z1, an existing note kept");
    TEST_CHECK(telemetry_format_limit_end_note(n, sizeof(n), 36, false) == 9 && strcmp(n, "limit 36h") == 0, "TIMELIMIT: the event says the limit ended the firing, with its hours");
    char ln[EVENT_LOG_NOTE_LEN];
    TEST_CHECK(telemetry_format_limit_end_note(ln, sizeof(ln), 168, true) == 15 && strcmp(ln, "limit 168h cool") == 0, "TIMELIMIT: in the cooling, the longest form fits the note field whole");
}

// G4CLIMB: the event note of a plateau end ("plateau z<n>"), an existing dwc= note kept only when both fit.
static void test_plateau_end_note(void)
{
    char n[EVENT_LOG_NOTE_LEN];
    TEST_SECTION("G4CLIMB: plateau end note");
    (void)telemetry_format_plateau_end_note(n, sizeof(n), NULL, 2);
    TEST_CHECK(strcmp(n, "plateau z2") == 0, "no existing note: plateau z2");
    (void)telemetry_format_plateau_end_note(n, sizeof(n), "dwc=120s", 3);
    TEST_CHECK(strcmp(n, "plateau z3") == 0, "an existing dwc= note that does not fit: the plateau note wins (the record that a guard ended the run)");
    char big[64];
    (void)telemetry_format_plateau_end_note(big, sizeof(big), "dwc=9s", 1);
    TEST_CHECK(strcmp(big, "dwc=9s plateau z1") == 0, "with room both are kept, dwc= first");
    strcpy(n, "dwc=5s");
    (void)telemetry_format_plateau_end_note(n, sizeof(n), n, 2);
    TEST_CHECK(n[0] != '\0' && strstr(n, "plateau z2") != NULL, "aliased in/out is safe");
    char tiny[5];
    TEST_CHECK(telemetry_format_plateau_end_note(tiny, sizeof(tiny), NULL, 2) == 4 && tiny[4] == '\0', "a tiny buffer is truncated and terminated");
    TEST_CHECK(telemetry_format_plateau_end_note(tiny, 0, NULL, 2) == 0, "cap 0 writes nothing");
}

// onezone1a: the event note of the guard 1 J7 end ("g1 short z<n>"), an existing dwc= note kept.
static void test_j7_end_note(void)
{
    char n[EVENT_LOG_NOTE_LEN];
    TEST_SECTION("onezone1a: J7 end note");
    (void)telemetry_format_j7_end_note(n, sizeof(n), NULL, 1);
    TEST_CHECK(strcmp(n, "g1 short z1") == 0, "no existing note: g1 short z1");
    (void)telemetry_format_j7_end_note(n, sizeof(n), "dwc=9s", 2);
    TEST_CHECK(strcmp(n, "dwc=9s g1s z2") == 0, "an existing dwc= note is kept, compact form when the full one does not fit");
    char big[64];
    (void)telemetry_format_j7_end_note(big, sizeof(big), "dwc=9s", 2);
    TEST_CHECK(strcmp(big, "dwc=9s g1 short z2") == 0, "with room: dwc= first, full note");
    strcpy(n, "dwc=120s");
    (void)telemetry_format_j7_end_note(n, sizeof(n), n, 3);
    TEST_CHECK(strcmp(n, "dwc=120s g1s z3") == 0, "aliased in/out is safe and the result is terminated");
}

// g4follow: the event note of guard 4's hand-off.
static void test_g4_follow_note(void)
{
    char n[EVENT_LOG_NOTE_LEN];
    TEST_SECTION("g4follow: hand-off event note");
    (void)telemetry_format_g4_follow_note(n, sizeof(n), 2, 1);
    TEST_CHECK(strcmp(n, "g4 stall z2>z1") == 0, "zone 2 now driven from zone 1: g4 stall z2>z1 (names both zones and the cause)");
    (void)telemetry_format_g4_follow_note(n, sizeof(n), 3, 0);
    TEST_CHECK(strcmp(n, "g4 stall z3") == 0, "no followed zone known yet: the zone and the cause");
    (void)telemetry_format_g4_follow_note(n, sizeof(n), 8, 7);
    TEST_CHECK(strcmp(n, "g4 stall z8>z7") == 0 && strlen(n) < EVENT_LOG_NOTE_LEN, "the widest real case fits the 16-byte note field");
    (void)telemetry_format_g4_follow_note(n, sizeof(n), 99, 99);
    TEST_CHECK(strcmp(n, "g4 stall z99>z99") != 0 && n[EVENT_LOG_NOTE_LEN - 1] == '\0', "an absurd zone number is truncated and terminated, never overruns");
    (void)telemetry_format_g4_follow_note(n, sizeof(n), -4, 200);
    TEST_CHECK(strcmp(n, "g4 stall z0") == 0, "out of range zones are written as 0 and no followed zone");
    char tiny[5];
    size_t l = telemetry_format_g4_follow_note(tiny, sizeof(tiny), 2, 1);
    TEST_CHECK(l == 4 && tiny[4] == '\0', "a tiny buffer is truncated and terminated");
    TEST_CHECK(telemetry_format_g4_follow_note(tiny, 0, 2, 1) == 0, "cap 0 writes nothing");
}

// LEADBACK second review L1: the deferral event is written once per deferral, not again after a pause or at the end.
static void test_leadback_event_due(void)
{
    TEST_SECTION("LEADBACK: the deferral event once per deferral");
    bool prev = false;
    TEST_CHECK(!telemetry_leadback_event_due(&prev, false, true) && !prev, "no deferral: no event");
    TEST_CHECK(telemetry_leadback_event_due(&prev, true, true) && prev, "the flag newly set while running: one event");
    TEST_CHECK(!telemetry_leadback_event_due(&prev, true, true), "the next poll: no second event");
    TEST_CHECK(!telemetry_leadback_event_due(&prev, true, false) && prev, "paused (the flag stays set): no event");
    TEST_CHECK(!telemetry_leadback_event_due(&prev, true, true), "running again after the pause: no second event");
    TEST_CHECK(!telemetry_leadback_event_due(&prev, true, false) && !telemetry_leadback_event_due(&prev, true, false), "the end of the run (flag kept): no event");
    TEST_CHECK(!telemetry_leadback_event_due(&prev, false, true) && !prev, "the next run start clears the flag: re-armed");
    TEST_CHECK(telemetry_leadback_event_due(&prev, true, true), "a deferral in the next run: one event again");
    prev = false;
    TEST_CHECK(!telemetry_leadback_event_due(&prev, true, false), "a flag seen while the run is not RUNNING is no event");
    TEST_CHECK(!telemetry_leadback_event_due(NULL, true, true), "no state, no event");
}

// B-L3: the autotune event edge. A DONE result restored after a restart is not an event of this boot (it used to log TUNE_STARTED every boot).
static void test_autotune_event_edge_restored_done_is_silent(void)
{
    TEST_SECTION("autotune event edge: a restored DONE logs nothing; a real run still logs started / done / aborted");
    TEST_CHECK(autotune_event_code_for_transition(AUTOTUNE_ENGINE_IDLE, AUTOTUNE_ENGINE_DONE, true) == -1, "IDLE -> DONE restored from flash: no event");
    TEST_CHECK(autotune_event_code_for_transition(AUTOTUNE_ENGINE_DONE, AUTOTUNE_ENGINE_DONE, true) == -1, "DONE -> DONE: no event");
    TEST_CHECK(autotune_event_code_for_transition(AUTOTUNE_ENGINE_IDLE, AUTOTUNE_ENGINE_ALLZONES, false) == EVENT_CODE_TUNE_STARTED, "a start logs STARTED");
    TEST_CHECK(autotune_event_severity(EVENT_CODE_TUNE_DONE, 0u) == EVENT_LOG_SEV_INFO && autotune_event_note(EVENT_CODE_TUNE_DONE, 0u) == NULL, "M1: a plain DONE is an INFO event with no note");
    TEST_CHECK(autotune_event_severity(EVENT_CODE_TUNE_DONE, AUTOTUNE_AZ_FLAG_TEST_STOP | AUTOTUNE_AZ_FLAG_HR_FIRED) == EVENT_LOG_SEV_WARN &&
                   strcmp(autotune_event_note(EVENT_CODE_TUNE_DONE, AUTOTUNE_AZ_FLAG_TEST_STOP), "test stop") == 0,
               "M1: a DONE with the test-stop flag is a WARN event noted test stop");
    TEST_CHECK(autotune_event_severity(EVENT_CODE_TUNE_ABORTED, 0u) == EVENT_LOG_SEV_WARN && autotune_event_severity(EVENT_CODE_TUNE_STARTED, AUTOTUNE_AZ_FLAG_TEST_STOP) == EVENT_LOG_SEV_INFO,
               "M1: an abort stays WARN, the flag only matters on DONE");
    TEST_CHECK(autotune_event_code_for_transition(AUTOTUNE_ENGINE_ALLZONES, AUTOTUNE_ENGINE_DONE, false) == EVENT_CODE_TUNE_DONE, "a live DONE logs DONE");
    TEST_CHECK(autotune_event_code_for_transition(AUTOTUNE_ENGINE_ALLZONES, AUTOTUNE_ENGINE_ABORTED, false) == EVENT_CODE_TUNE_ABORTED, "an abort logs ABORTED");
    TEST_CHECK(autotune_event_code_for_transition(AUTOTUNE_ENGINE_IDLE, AUTOTUNE_ENGINE_DONE, false) == EVENT_CODE_TUNE_STARTED, "a non-restored IDLE -> DONE keeps the old STARTED edge (only the restored one is silenced)");
}

static void test_tc_ride_episodes(void)
{
    TEST_SECTION("thermocouple ride-through events: once per episode, rate bound, notes (LEFTOVERS-1)");
    telemetry_tc_ride_t st;
    telemetry_tc_ride_reset(&st);
    uint32_t d = 0;
    TEST_CHECK(telemetry_tc_ride_step(&st, false, 10, &d) == TELEMETRY_TC_RIDE_NONE, "not riding: nothing");
    TEST_CHECK(telemetry_tc_ride_step(&st, true, 100, &d) == TELEMETRY_TC_RIDE_LOST, "loss starts: one lost event");
    TEST_CHECK(telemetry_tc_ride_step(&st, true, 105, &d) == TELEMETRY_TC_RIDE_NONE, "still riding: nothing more");
    TEST_CHECK(telemetry_tc_ride_step(&st, false, 460, &d) == TELEMETRY_TC_RIDE_BACK && d == 360u, "back: one event with the seconds without it");
    TEST_CHECK(telemetry_tc_ride_step(&st, true, 500, &d) == TELEMETRY_TC_RIDE_NONE, "loose contact: a second loss inside 10 min is not written");
    TEST_CHECK(telemetry_tc_ride_step(&st, false, 520, &d) == TELEMETRY_TC_RIDE_NONE, "...and its back neither");
    TEST_CHECK(telemetry_tc_ride_step(&st, true, 100 + TELEMETRY_TC_RIDE_MIN_GAP_S, &d) == TELEMETRY_TC_RIDE_LOST, "after the gap a new episode is written");
    TEST_CHECK(telemetry_tc_ride_step(&st, false, 100 + TELEMETRY_TC_RIDE_MIN_GAP_S + 5, &d) == TELEMETRY_TC_RIDE_BACK && d == 5u, "its back follows");
    char n[EVENT_LOG_NOTE_LEN];
    (void)telemetry_format_tc_ride_note(n, sizeof(n), 2, -1);
    TEST_CHECK(strcmp(n, "tc lost z2") == 0, "lost note");
    (void)telemetry_format_tc_ride_note(n, sizeof(n), 2, 45);
    TEST_CHECK(strcmp(n, "tc back z2 45s") == 0, "back note in seconds");
    (void)telemetry_format_tc_ride_note(n, sizeof(n), 2, 420);
    TEST_CHECK(strcmp(n, "tc back z2 7m") == 0, "back note in minutes");
    (void)telemetry_format_tc_ride_note(n, sizeof(n), 3, 4020);
    TEST_CHECK(strcmp(n, "tc back z3 1h7m") == 0, "back note in hours");
}

int main(void)
{
    test_autotune_event_edge_restored_done_is_silent();
    test_firing_well_formed();
    test_firing_all_invalid();
    test_autotune_stepping();
    test_autotune_done_step_model();
    test_autotune_aborted_sanitizes_reason();
    test_autotune_aborted_reason_is_plain_celsius();
    test_firing_undersized_buffer_never_overflows();
    test_autotune_undersized_buffer_never_overflows();
    test_encode_rate_byte_never_produces_zero();
    test_lag_event_no_edge_returns_none();
    test_lag_event_started_uses_current_fields();
    test_lag_event_cleared_uses_remembered_prev_fields();
    test_firing_event_allowed_for_autotune_run();
    test_drift_end_note();
    test_plateau_end_note();
    test_heatwork_end_note();
    test_j7_end_note();
    test_g4_follow_note();
    test_leadback_event_due();
    test_tc_ride_episodes();

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
