// Campaign 8: handler-level matrix for POST /api/profile_exec/{start,stop,pause,resume}
// and the ack_last_run route, compiled from the REAL dashboard_exec_http.c with the
// real system_mode_gate.c. Executor, readiness facts, danger_mode, run_state are fakes
// that COUNT calls, so every refusal is asserted as "executor never invoked" (module
// state), not just by the reply status.
//
// Observations recorded in docs/audits/HOST_TEST_CAMPAIGN_FINDINGS_2026-10-09.md (K8-xx).
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_test_failures = 0;
int g_test_count = 0;

#include "test_common.h"
#include "esp_heap_caps.h" // stub (persist_scratch.h needs it too)

#define KILNCTL_PERSIST_SCRATCH_TEST_HOOK 1
size_t persist_scratch_test_fail_size = 0;
int persist_scratch_test_fail_nth = 0;
int persist_scratch_test_seen = 0;
#define __attribute__(x)
#include "../drivers/control/cross_zone_start_gate.h" /* ATWIN M3: the real start text for the longest-reply test */
#include "../drivers/common/unit_text.h"
#include "../drivers/http/dashboard_exec_http.c"
/* The REAL dashboard_json.c (json_escape, json_append_clamped, append_trim_drop_json, append_exec_witness_zones_json, the weak_release appender);
 * only the firing-history formatter keeps this file's own simplified stand-in below, so it is renamed out of the way. */
#define dashboard_format_firing_history_json real_dashboard_format_firing_history_json
#include "../drivers/http/dashboard_json.c"
#undef dashboard_format_firing_history_json

/* ---- fakes ---- */
static int64_t f_plan_total = 600;
static float f_at_est = -1.0f;
int64_t profile_feasibility_plan_curve(const profile_segment_t *s, uint8_t n, float start_c, profile_plan_point_t *pts, size_t cap, size_t *cnt)
{
    (void)s; (void)n; (void)start_c; (void)pts; (void)cap;
    if (cnt) *cnt = 0;
    return f_plan_total;
}
float autotune_engine_get_est_remaining_s(void) { return f_at_est; }
static float f_at_test_c = NAN;
float autotune_engine_get_test_c(void) { return f_at_test_c; }
static const char *f_runs = "[0,3600,1,600]";
size_t profile_executor_get_run_kinds_json(char *buf, size_t cap)
{
    const size_t n = strlen(f_runs);
    if (n + 1u > cap) return 0;
    memcpy(buf, f_runs, n + 1u);
    return n;
}
static uint32_t f_hold_max = 0u, f_hold_need = 0u;
static int f_hold_reads;
void autotune_engine_get_hold_times_s(uint32_t *m, uint32_t *r) { f_hold_reads++; *m = f_hold_max; *r = f_hold_need; }
static bool f_warm_hold;
bool autotune_engine_get_warmup_hold(void) { return f_warm_hold; }
static bool f_boot_fs;
bool run_state_boot_finish_short(uint8_t *weak_reason, uint8_t *weak_mask) { if (f_boot_fs) { *weak_reason = 8; *weak_mask = 1; } return f_boot_fs; }
/* GET /api/profile_exec (ATDWELL-A M3): the live status the handler reads; the other readers it calls are quiet fakes. */
static profile_exec_status_t f_exec_st;
void profile_executor_get_status(profile_exec_status_t *out) { *out = f_exec_st; }
void profile_executor_get_weak_release(profile_exec_weak_release_t *out) { memset(out, 0, sizeof(*out)); }
static float f_defer_rate, f_defer_peak, f_defer_reading; /* G4SAG-R1 M6: the deferral's measured climb (0 rate = none) */
bool profile_executor_get_defer_estimate(float *rate, float *peak, float *reading) { if (!(f_defer_rate > 0.0f)) return false; *rate = f_defer_rate; *peak = f_defer_peak; *reading = f_defer_reading; return true; }
bool run_state_get_boot_record(run_state_record_t *out) { (void)out; return false; }
/* WP7b: json_escape / json_append_clamped / append_trim_drop_json are the REAL ones from dashboard_json.c (included above). */
static uint8_t f_td_mask, f_td_why, f_td_zone;
bool profile_executor_get_trim_drop(uint8_t *mask, uint8_t *why, uint8_t *zone)
{
    if (mask) *mask = f_td_mask;
    if (why) *why = f_td_why;
    if (zone) *zone = f_td_zone;
    return true;
}
int cone_table_count(void) { return 0; }
const cone_table_entry_t *cone_table_get(int i) { (void)i; return NULL; }
static readiness_gate_facts_t f_facts;
void readiness_gate_collect(readiness_gate_facts_t *out) { *out = f_facts; }

static int f_run_calls, f_halt_calls, f_pause_calls, f_resume_calls, f_ack_calls;
static uint8_t f_run_id;
static bool f_run_result = true, f_pause_result = true, f_resume_result = true, f_ack_result = true;
static const char *f_run_err = "";
static const char *f_run_item; /* decision 70: the readiness item of the refusal ("tc_fault" / "tc_suspect"), NULL for a plain 400 */
const char *profile_executor_start_refusal_item(void) { return f_run_item; }
bool profile_executor_run(uint8_t id, char *err, size_t cap)
{
    f_run_calls++;
    f_run_id = id;
    if (!f_run_result) {
        snprintf(err, cap, "%s", f_run_err);
    }
    return f_run_result;
}
void profile_executor_halt(void) { f_halt_calls++; }
uint8_t profile_executor_run_limit_h(void) { return 36u; }
static int64_t f_start_plan_s = 777;
int64_t profile_executor_start_plan_s(const profile_t *p) { (void)p; return f_start_plan_s; } /* LEFTOVERS-1 */
static bool f_faulted, f_az_active, f_at_single;
bool autotune_engine_is_active_unlocked(void) { return f_at_single; }
static int f_op_abort_calls;
bool profile_executor_state_is_faulted(void) { return f_faulted; }
bool autotune_engine_allzones_active(void) { return f_az_active; }
bool autotune_engine_allzones_active_unlocked(void) { return f_az_active; }
void autotune_engine_abort_operator(const char *reason) { (void)reason; f_op_abort_calls++; }
bool profile_executor_pause(void) { f_pause_calls++; return f_pause_result; }
bool profile_executor_resume(void) { f_resume_calls++; return f_resume_result; }
static char f_resume_why[256];
bool profile_executor_resume_refusal(char *out, size_t cap)
{
    snprintf(out, cap, "%s", f_resume_why);
    return out[0] != 0;
}
bool run_state_acknowledge(void) { f_ack_calls++; return f_ack_result; }

/* ---- TEST_TRIP link fakes ---- */
static int f_tt_calls;
static esp_err_t f_tt_err;
static safety_link_test_trip_outcome_t f_tt_outcome;
static uint8_t f_tt_seq;
static bool f_tt_recovery;
static bool f_tt_peer_known;
static uint16_t f_tt_peer;
esp_err_t safety_link_send_test_trip(SafetyLinkClass *link, safety_link_test_trip_outcome_t *out_outcome,
                                     uint8_t *out_trip_seq)
{
    (void)link;
    f_tt_calls++;
    *out_outcome = f_tt_outcome;
    *out_trip_seq = f_tt_seq;
    return f_tt_err;
}
static safety_link_status_t f_tt_status;
static esp_err_t f_tt_status_err;
esp_err_t safety_link_get_status(SafetyLinkClass *link, safety_link_status_t *out)
{
    (void)link;
    if (f_tt_status_err == ESP_OK) {
        *out = f_tt_status;
    }
    return f_tt_status_err;
}
bool boot_guard_is_recovery_mode(void) { return f_tt_recovery; }
esp_err_t safety_link_get_peer_version_status(SafetyLinkClass *link, bool *known, bool *a, uint16_t *proto, uint16_t *b)
{
    (void)link; (void)a; (void)b;
    *known = f_tt_peer_known;
    *proto = f_tt_peer;
    return ESP_OK;
}

static bool f_danger;
bool danger_mode_active(void) { return f_danger; }
bool danger_mode_blocks_start(void) { return f_danger; }
bool watchdog_cfg_panic_disabled(void) { return false; }

/* ---- history.csv fakes (histlead) ---- */
static profile_history_entry_t f_hist[3];
static size_t f_hist_n;
size_t profile_executor_get_history(profile_history_entry_t *out, size_t start, size_t max)
{
    size_t k = 0;
    for (size_t i = start; i < f_hist_n && k < max; i++) out[k++] = f_hist[i];
    return k;
}
static char s_csv[4096];
static size_t s_csv_len;
static char s_hdr_k[8][40], s_hdr_v[8][40]; /* WEBGRAPH-C: every header set (the pointer is kept as the real server keeps it; copied at the call) */
static int s_hdr_n;
static const char *s_hdr_ptr[8];
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *k, const char *v)
{
    (void)r;
    if (s_hdr_n < 8) { snprintf(s_hdr_k[s_hdr_n], 40, "%s", k); snprintf(s_hdr_v[s_hdr_n], 40, "%s", v); s_hdr_ptr[s_hdr_n] = v; s_hdr_n++; }
    return ESP_OK;
}
static ktl_snapshot_t f_ksnap;
bool profile_executor_kiln_log_snapshot(ktl_snapshot_t *out) { *out = f_ksnap; return out->valid; }
esp_err_t httpd_resp_send_chunk(httpd_req_t *r, const char *b, ssize_t n)
{
    (void)r;
    if (b && n > 0 && s_csv_len + (size_t)n < sizeof(s_csv)) { memcpy(s_csv + s_csv_len, b, (size_t)n); s_csv_len += (size_t)n; s_csv[s_csv_len] = 0; }
    return ESP_OK;
}

/* ---- transport ---- */
static int s_status;
static char s_reply[512];
static char s_reply_big[16384]; /* the whole body of a reply that does not fit s_reply (GET /api/profile_exec) */
static int s_sends;
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) { (void)r; s_status = atoi(s); return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { (void)r; (void)t; return ESP_OK; }
esp_err_t httpd_resp_send(httpd_req_t *r, const char *b, ssize_t n)
{
    (void)r;
    s_sends++;
    snprintf(s_reply, sizeof(s_reply), "%.*s", (int)n, b);
    snprintf(s_reply_big, sizeof(s_reply_big), "%.*s", (int)n, b);
    return ESP_OK;
}
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s) { return httpd_resp_send(r, s, (ssize_t)strlen(s)); }
esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t e, const char *m)
{
    (void)r;
    s_sends++;
    s_status = (int)e;
    snprintf(s_reply, sizeof(s_reply), "%s", m ? m : "");
    return ESP_OK;
}

static const char *s_body;
static size_t s_off, s_chunk, s_fail_after;
static int s_fail_ret;
int httpd_req_recv(httpd_req_t *r, char *buf, size_t len)
{
    (void)r;
    size_t blen = s_body ? strlen(s_body) : 0;
    if (s_off >= s_fail_after) {
        return s_fail_ret;
    }
    if (s_off >= blen) {
        return 0;
    }
    size_t n = blen - s_off;
    if (n > len) n = len;
    if (n > s_chunk) n = s_chunk;
    if (s_off + n > s_fail_after) n = s_fail_after - s_off;
    memcpy(buf, s_body + s_off, n);
    s_off += n;
    return (int)n;
}

static int post(esp_err_t (*h)(httpd_req_t *), const char *body, long long clen, size_t fail_after, int fail_ret)
{
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = clen;
    s_body = body;
    s_off = 0;
    s_chunk = 2;
    s_fail_after = fail_after;
    s_fail_ret = fail_ret;
    s_status = 200;
    s_reply[0] = 0;
    (void)h(&req);
    return s_status;
}
static int post_ok(esp_err_t (*h)(httpd_req_t *), const char *body)
{
    return post(h, body, (long long)strlen(body), (size_t)-1, 0);
}

static void reset(void)
{
    memset(&f_facts, 0, sizeof(f_facts));
    f_run_calls = f_halt_calls = f_pause_calls = f_resume_calls = f_ack_calls = 0;
    f_run_result = f_pause_result = f_resume_result = f_ack_result = true;
    f_run_err = "";
    f_run_item = NULL;
    f_resume_why[0] = 0;
    f_danger = false;
    f_run_id = 0xEE;
}

static void test_start_gates(void)
{
    TEST_SECTION("start: recovery-mode gate, readiness gate, danger-mode: executor never invoked");
    reset();
    f_facts.recovery_mode = true;
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=1") == 409, "recovery mode -> 409");
    TEST_CHECK(strstr(s_reply, "\"ok\":false") != NULL, "refusal is JSON");
    TEST_CHECK(f_run_calls == 0, "recovery refusal: executor never started");
    reset();
    f_facts.crash_have_record = true; /* unacknowledged crash blocks */
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=1") == 409 && f_run_calls == 0,
               "unacknowledged crash -> 409, executor not started");
    reset();
    f_facts.safety_link_up = false;
    f_facts.safety_trip_mask = 0x0020;
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=1") == 409 && f_run_calls == 0,
               "safety trip -> 409, executor not started");
    reset();
    f_facts.safety_link_up = true;
    f_facts.estop_verified = true;
    {
        char m[192];
        TEST_CHECK(readiness_gate_evaluate(&f_facts, m, sizeof(m)) == READINESS_GATE_OK, "setup: readiness passes");
    }
    f_danger = true;
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=1") == 409 && f_run_calls == 0,
               "danger mode active: 409, executor not started");
    TEST_CHECK(strstr(s_reply, "danger mode") != NULL, "refusal names danger mode");
    f_danger = false;
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=1") == 200 && f_run_calls == 1, "control: same facts start when danger off");
    /* decision 70: a suspect-thermocouple latch and a faulted thermocouple are 409s naming the readiness item (the page links /settings/zones);
     * profile_executor_run() decides both for every start path, the handler only maps its refusal item. */
    reset();
    f_facts.safety_link_up = true;
    f_facts.estop_verified = true;
    f_run_result = false;
    f_run_err = "zone 2 thermocouple read far high on the last firing's cones: check or replace it";
    f_run_item = "tc_suspect";
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=1") == 409 && f_run_calls == 1, "suspect thermocouple latched: 409");
    TEST_CHECK(strstr(s_reply, "\"readiness_item\":\"tc_suspect\"") != NULL && strstr(s_reply, "zone 2 thermocouple") != NULL,
               "the refusal names the zone and carries the tc_suspect item key");
    f_run_err = "zone 1 thermocouple is faulted -- repair or disable it on the zones page (/settings/zones) before firing";
    f_run_item = "tc_fault";
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=1") == 409, "faulted thermocouple: 409 (was 400)");
    TEST_CHECK(strstr(s_reply, "\"readiness_item\":\"tc_fault\"") != NULL && strstr(s_reply, "zone 1 thermocouple is faulted") != NULL,
               "the refusal names the zone and carries the tc_fault item key");
    f_run_err = "zone 2 has no PID constants -- set them or run autotune on the zones page (/settings/zones) before firing";
    f_run_item = "pid_missing";
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=1") == 409, "decision 71: no PID constants: 409");
    TEST_CHECK(strstr(s_reply, "\"readiness_item\":\"pid_missing\"") != NULL && strstr(s_reply, "zone 2 has no PID") != NULL,
               "decision 71: the refusal names the zone and carries the pid_missing item key");
    f_run_err = "profile has no segments";
    f_run_item = NULL;
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=1") == 400 && strstr(s_reply, "readiness_item") == NULL, "control: any other refusal stays a plain 400");
    { /* ATWIN M3: the longest legal guard 8 start refusal (two 15 character zone names, 4 digit numbers) comes back whole: valid JSON, the full text, no bytes after the closing brace */
        static char text[READINESS_GATE_MSG_CAP], want[READINESS_GATE_MSG_CAP + 64];
        cross_zone_start_text(text, sizeof(text), "ABCDEFGHIJKLMNO", "abcdefghijklmno", 1832.0, 1800.0, "F");
        snprintf(want, sizeof(want), "{\"ok\":false,\"error\":\"%s\"}", text);
        f_run_err = text;
        f_run_item = NULL;
        TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=1") == 400, "guard 8 start refusal with two longest names: 400");
        TEST_CHECK(strlen(text) > 160 && strcmp(s_reply, want) == 0, "the reply is the whole text in valid JSON (no truncation, nothing behind the closing brace)");
        f_run_err = "";
    }
}

static void test_start_body(void)
{
    TEST_SECTION("start: body truncation, recv errors, bad ids, duplicate keys");
    reset();
    /* make the readiness gate pass: find a fact set that evaluates OK */
    char msg[192];
    readiness_gate_facts_t ok = f_facts;
    ok.safety_link_up = true;
    ok.estop_verified = true;
    ok.pico_update_blocked = false;
    ok.ct_attribution = (readiness_ct_attribution_fact_t)0;
    bool passes = readiness_gate_evaluate(&ok, msg, sizeof(msg)) == READINESS_GATE_OK;
    if (!passes) {
        ok.safety_link_up = true;
        passes = readiness_gate_evaluate(&ok, msg, sizeof(msg)) == READINESS_GATE_OK;
    }
    TEST_CHECK(passes, "found a readiness fact set that passes the gate (test setup)");
    f_facts = ok;
    const char *bad[] = { "", "id", "id=", "id=abc", "id=-1", "id=256", "id=1.5", "id=99999999999", "x=1", "id=1x", "id=%00" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        int st = bad[i][0] ? post_ok(profile_exec_start_post_handler, bad[i])
                           : post(profile_exec_start_post_handler, bad[i], 0, (size_t)-1, 0);
        char m[96];
        snprintf(m, sizeof(m), "body [%s] -> 400, executor not started", bad[i]);
        TEST_CHECK(st == 400 && f_run_calls == 0, m);
    }
    TEST_CHECK(post(profile_exec_start_post_handler, "id=1", 33, (size_t)-1, 0) == 400 && f_run_calls == 0,
               "content_len 33 (> cap) -> 400");
    TEST_CHECK(post(profile_exec_start_post_handler, "id=1", -1, (size_t)-1, 0) == 400 && f_run_calls == 0,
               "content_len -1 -> 400");
    TEST_CHECK(post(profile_exec_start_post_handler, "id=1", 12, (size_t)-1, 0) == 400 && f_run_calls == 0,
               "declared longer than delivered (truncated) -> 400");
    TEST_CHECK(post(profile_exec_start_post_handler, "id=1", 4, 2, 0) == 400 && f_run_calls == 0, "peer closes mid-body -> 400");
    TEST_CHECK(post(profile_exec_start_post_handler, "id=1", 4, 2, -1) == 400 && f_run_calls == 0, "recv error -> 400");
    /* short declared length drops the trailing digit: id=1 vs id=12 */
    TEST_CHECK(post(profile_exec_start_post_handler, "id=12", 4, (size_t)-1, 0) == 200 && f_run_calls == 1 && f_run_id == 1,
               "declared length bounds the parse: only 'id=1' is read");
    reset();
    f_facts = ok;
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=3&id=4") == 200 && f_run_calls == 1 && f_run_id == 3,
               "duplicate id: first occurrence wins, started once");
    reset();
    f_facts = ok;
    f_run_result = false;
    f_run_err = "no such profile";
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=200") == 400 && f_run_calls == 1, "executor refusal -> 400");
    TEST_CHECK(strstr(s_reply, "no such profile") != NULL, "executor's reason is relayed");
    reset();
    f_facts = ok;
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=0") == 200 && f_run_id == 0, "id 0 accepted");
    TEST_CHECK(strcmp(s_reply, "{\"ok\":true,\"trim_drop\":{\"mask\":0,\"why\":0,\"zone\":0}}") == 0, "WP7b: the start answer names no dropped trims");
    f_facts = ok;
    f_td_mask = 0x05; f_td_why = 3; f_td_zone = 2;
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=0") == 200 &&
                   strcmp(s_reply, "{\"ok\":true,\"trim_drop\":{\"mask\":5,\"why\":3,\"zone\":2}}") == 0,
               "WP7b: the start answer carries the dropped trim mask, verdict and zone");
    f_td_mask = f_td_why = f_td_zone = 0;
    TEST_CHECK(post_ok(profile_exec_start_post_handler, "id=255") == 200 && f_run_id == 255, "id 255 accepted");
}

static const char *f_query; /* defined with its initializer further down */
static void test_stop_pause_resume(void)
{
    TEST_SECTION("stop / pause / resume / ack");
    reset();
    f_pause_result = false;
    TEST_CHECK(post_ok(profile_exec_pause_post_handler, "") == 400 && f_pause_calls == 1, "pause with nothing running -> 400");
    f_resume_result = false;
    TEST_CHECK(post_ok(profile_exec_resume_post_handler, "") == 400 && f_resume_calls == 1, "resume with nothing paused -> 400");
    TEST_CHECK(strstr(s_reply, "nothing paused") != NULL, "no gate refusal -> generic text");
    snprintf(f_resume_why, sizeof(f_resume_why), "the safety processor is tripped (clear the trip first) -- resume");
    TEST_CHECK(post_ok(profile_exec_resume_post_handler, "") == 400 && strstr(s_reply, "tripped") != NULL,
               "F5HOLDERFX4 LOW-1: gate refusal carries its reason, not 'nothing paused'");
    /* LOW-1: a 190-char refusal (the longest single-bit text plus " -- resume") reaches the client whole */
    memset(f_resume_why, 'x', 179); memcpy(f_resume_why + 179, " -- resume", 11);
    TEST_CHECK(post_ok(profile_exec_resume_post_handler, "") == 400 && strstr(s_reply, " -- resume") != NULL,
               "resume refusal of 189 chars keeps its tail (reply buffer >= READINESS_GATE_MSG_CAP)");
    f_resume_why[0] = 0;
    f_pause_result = true;
    TEST_CHECK(post_ok(profile_exec_pause_post_handler, "") == 200 && f_pause_calls == 2, "pause ok -> 200");
    TEST_CHECK(post_ok(profile_exec_stop_post_handler, "") == 200 && f_halt_calls == 1, "stop halts exactly once");
    TEST_CHECK(f_run_calls == 0, "none of these started a run");
    f_ack_result = false;
    TEST_CHECK(post_ok(profile_exec_ack_last_run_post_handler, "") == 400 && f_ack_calls == 1, "ack with nothing -> 400");
    /* stop must work in recovery mode and with gates failing: it is the safe direction */
    f_facts.recovery_mode = true;
    f_danger = true;
    TEST_CHECK(post_ok(profile_exec_stop_post_handler, "") == 200 && f_halt_calls == 2, "stop is never gated");
}

/* L4: a FAULTED executor with the all-zones engine active: a bare Stop ends the engine only and keeps the fault; ack=1 is the explicit clear. */
static void test_stop_keeps_fault_with_live_engine(void)
{
    reset();
    f_op_abort_calls = 0;
    f_faulted = true;
    f_az_active = true;
    f_query = "";
    TEST_CHECK(post_ok(profile_exec_stop_post_handler, "") == 200 && f_halt_calls == 0 && f_op_abort_calls == 1,
               "L4: faulted executor + live engine, bare Stop: the engine is asked, the executor is NOT halted (the fault and its reason stay)");
    f_query = "ack=1";
    TEST_CHECK(post_ok(profile_exec_stop_post_handler, "") == 200 && f_halt_calls == 1 && f_op_abort_calls == 1,
               "L4: ... with ack=1 the executor is halted (fault cleared) and the engine is asked by that halt, not by the handler");
    f_query = "ack=0";
    TEST_CHECK(post_ok(profile_exec_stop_post_handler, "") == 200 && f_halt_calls == 1 && f_op_abort_calls == 2, "L4: ack=0 is no acknowledge");
    f_az_active = false;
    f_query = "";
    TEST_CHECK(post_ok(profile_exec_stop_post_handler, "") == 200 && f_halt_calls == 2 && f_op_abort_calls == 2,
               "L4: faulted, no engine: a bare Stop clears the fault as before (every other client keeps working)");
    f_faulted = false;
    f_az_active = true;
    TEST_CHECK(post_ok(profile_exec_stop_post_handler, "") == 200 && f_halt_calls == 3 && f_op_abort_calls == 2,
               "L4: live engine, executor not faulted: the halt as before");
    f_az_active = false;
    f_query = "profile_id=3";
}

static int tt_post(const char *body, esp_err_t err, safety_link_test_trip_outcome_t outcome, uint8_t seq)
{
    static int dummy_link;
    s_dash.safety = (SafetyLinkClass *)&dummy_link;
    f_tt_calls = 0;
    f_tt_err = err;
    f_tt_outcome = outcome;
    f_tt_seq = seq;
    return post_ok(safety_test_trip_post_handler, body);
}

static void test_safety_test_trip(void)
{
    TEST_SECTION("POST /api/safety/test_trip: confirm gate, recovery refusal, outcome-to-status mapping");
    reset();
    f_tt_recovery = false;
    f_tt_peer_known = true;
    f_tt_peer = 17u;
    TEST_CHECK(tt_post("", ESP_OK, SAFETY_LINK_TEST_TRIP_ACCEPTED, 3) == 400 && f_tt_calls == 0,
               "no confirm -> 400, link never asked");
    TEST_CHECK(tt_post("confirm=0", ESP_OK, SAFETY_LINK_TEST_TRIP_ACCEPTED, 3) == 400 && f_tt_calls == 0,
               "confirm=0 -> 400, link never asked");
    f_tt_recovery = true;
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_ACCEPTED, 3) == 409 && f_tt_calls == 0 &&
                   strstr(s_reply, "recovery_mode") != NULL, "recovery mode -> 409, link never asked");
    f_tt_recovery = false;
    /* WP3 review LOW-2: the 200 reply reports the live DIAG read-back, never constants posing as observed. */
    memset(&f_tt_status, 0, sizeof(f_tt_status));
    f_tt_status_err = ESP_OK;
    f_tt_status.link_up = true;
    f_tt_status.diag_ever_received = true;
    f_tt_status.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    f_tt_status.diag_trip_reason = 4u;
    f_tt_status.diag_trip_mask = 8u;
    f_tt_status.diag_since_reboot = true;
    f_tt_status.diag_trip_seq_known = true;
    f_tt_status.diag_trip_seq = 3u;
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_ACCEPTED, 3) == 200 && f_tt_calls == 1 &&
                   strstr(s_reply, "\"trip_seq\":3") != NULL && strstr(s_reply, "\"readback\":true") != NULL &&
                   strstr(s_reply, "\"trip_reason\":4") != NULL && strstr(s_reply, "\"trip_mask\":8") != NULL &&
                   strstr(s_reply, "\"is_test\":true") != NULL, "accepted + DIAG read-back -> reason 4, mask 8, is_test");
    f_tt_status.diag_trip_reason = 2u; /* a real guard won the same tick */
    f_tt_status.diag_trip_mask = 2u;
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_ACCEPTED, 3) == 200 &&
                   strstr(s_reply, "\"trip_reason\":2") != NULL && strstr(s_reply, "\"trip_mask\":2") != NULL &&
                   strstr(s_reply, "\"is_test\":false") != NULL && strstr(s_reply, "\"trip_reason\":4") == NULL,
               "real guard won -> reply reports ITS reason/mask and is_test false, never 4/8");
    f_tt_status.diag_trip_reason = 5u; /* an older trip's DIAG (different trip_seq) is not this trip's readback */
    f_tt_status.diag_trip_seq = 2u;
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_ACCEPTED, 3) == 200 &&
                   strstr(s_reply, "\"readback\":false") != NULL, "INFO-A: DIAG with another trip_seq -> readback false");
    f_tt_status.diag_trip_seq = 3u;
    f_tt_status.diag_since_reboot = false;
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_ACCEPTED, 3) == 200 &&
                   strstr(s_reply, "\"readback\":false") != NULL, "LOW-C: previous-boot DIAG -> readback false");
    f_tt_status.diag_since_reboot = true;
    f_tt_status.link_up = false;
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_ACCEPTED, 3) == 200 &&
                   strstr(s_reply, "\"readback\":false") != NULL, "M4: link down -> readback false");
    f_tt_status.link_up = true;
    f_tt_status.diag_state = SAFETY_LINK_DIAG_STATE_ARMED; /* TRIPPED DIAG not seen yet */
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_ACCEPTED, 3) == 200 &&
                   strstr(s_reply, "\"readback\":false") != NULL &&
                   strstr(s_reply, "\"requested_trip_reason\":4") != NULL &&
                   strstr(s_reply, "\"trip_reason\"") == NULL, "no TRIPPED DIAG yet -> requested_* only, no observed claim");
    f_tt_status_err = ESP_FAIL;
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_ACCEPTED, 3) == 200 &&
                   strstr(s_reply, "\"readback\":false") != NULL, "status read fails -> readback false");
    f_tt_status_err = ESP_OK;
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_DUPLICATE, 0) == 409 &&
                   strstr(s_reply, "\"duplicate\"") != NULL && strstr(s_reply, "\"ok\":false") != NULL,
               "duplicate -> 409 ok:false (LOW-4)");
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_REFUSED_RATE_LIMIT, 0) == 409 &&
                   strstr(s_reply, "rate_limited") != NULL, "rate limit -> 409");
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_REFUSED_ALREADY_TRIPPED, 0) == 409 &&
                   strstr(s_reply, "already_tripped") != NULL, "Pico already tripped -> 409");
    TEST_CHECK(tt_post("confirm=1", ESP_ERR_INVALID_STATE, SAFETY_LINK_TEST_TRIP_LOCAL_ALREADY_TRIPPED, 0) == 409 &&
                   strstr(s_reply, "already_tripped") != NULL, "local already tripped -> 409");
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_REFUSED_BOOT_ID, 0) == 409 &&
                   strstr(s_reply, "boot_id_changed") != NULL, "boot id changed -> 409");
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_REFUSED_UPDATING, 0) == 409 &&
                   strstr(s_reply, "updating") != NULL, "updating -> 409");
    TEST_CHECK(tt_post("confirm=1", ESP_ERR_NOT_SUPPORTED, SAFETY_LINK_TEST_TRIP_LOCAL_PEER_TOO_OLD, 0) == 501 &&
                   strstr(s_reply, "pico_protocol_too_old") != NULL && strstr(s_reply, "\"pico_protocol\":17") != NULL,
               "old Pico (local) -> 501 naming its protocol");
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_REFUSED_PEER_VERSION, 0) == 501,
               "old Pico (Pico refused) -> 501");
    TEST_CHECK(tt_post("confirm=1", ESP_ERR_TIMEOUT, SAFETY_LINK_TEST_TRIP_NO_REPLY, 0) == 503 &&
                   strstr(s_reply, "no_reply") != NULL, "no reply -> 503");
    TEST_CHECK(tt_post("confirm=1", ESP_ERR_INVALID_STATE, SAFETY_LINK_TEST_TRIP_LOCAL_STALE, 0) == 503 &&
                   strstr(s_reply, "link_stale") != NULL, "stale link -> 503");
    TEST_CHECK(tt_post("confirm=1", ESP_OK, SAFETY_LINK_TEST_TRIP_REFUSED_BAD_FRAME, 0) == 502, "bad frame -> 502");
}

/* WP-WZ M3: the "weak_release" object of /api/profile_exec (the link stub for the status accessor aborts, so the pure builder is tested). */
static void test_weak_release_json(void)
{
    TEST_SECTION("WP-WZ weak_release JSON: names the weak zone, reason, held minutes, E and S");
    char buf[256];
    profile_exec_weak_release_t wr = {.zone = 1, .mask = 0x2, .reason = 1, .held_s = 840.0f, .e = 0.35f, .s = 0.34f, .short_c = {0, 38, 0}, .held_min_z = {0, 14, 0}};
    size_t o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(o > 0 && strstr(buf, "\"weak_release\":{\"zone\":1,\"mask\":2,\"reason\":\"equal_miss\",\"held_min\":14.0,\"e\":0.350,\"s\":0.340,\"short_c\":[0,38,0],\"held_min_z\":[0,14,0]},") != NULL,
               "equal-miss release is named with zone, mask, reason, held minutes, E and S");
    wr = (profile_exec_weak_release_t){.zone = -1, .lb_deferred = true, .lb_zone = 2};
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(o > 0 && strstr(buf, ",\"deferred\":true") != NULL, "LEADBACK: a deferred verdict adds \"deferred\":true to the weak_release object");
    TEST_CHECK(strstr(buf, "deferred_wait") == NULL, "LEADBACK: deferred but not waiting (a timed hold, a cool, a pause, the end): no \"deferred_wait\" key");
    wr = (profile_exec_weak_release_t){.zone = -1, .lb_deferred = true, .lb_wait = true, .lb_zone = 2};
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(o > 0 && strstr(buf, ",\"deferred\":true,\"deferred_wait\":true") != NULL, "LEADBACK: climbing or waiting after the deferral adds \"deferred_wait\":true");
    TEST_CHECK(strstr(buf, "deferred_why") == NULL && strstr(buf, "deferred_about") == NULL, "G4SAG-R1: a lead back-off deferral carries no creep reason and no \"about\"");
    wr = (profile_exec_weak_release_t){.zone = -1, .lb_deferred = true, .lb_wait = true, .lb_zone = 0, .lb_why = 2, .defer_slow = true};
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(o > 0 && strstr(buf, ",\"deferred\":true,\"deferred_why\":\"creep\",\"deferred_about\":true,\"deferred_wait\":true") != NULL, "G4SAG-R1: the knife deferral adds the plain reason \"creep\", \"about\" for the finish time, and the wait flag");
    wr = (profile_exec_weak_release_t){.zone = -1, .lb_deferred = true, .lb_wait = true, .lb_zone = 0, .lb_why = 3, .lb_dip = true};
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(o > 0 && strstr(buf, ",\"deferred\":true,\"deferred_dip\":true,\"deferred_wait\":true") != NULL && strstr(buf, "deferred_why") == NULL && strstr(buf, "deferred_about") == NULL, "G4SAG-WAIT: the ending put off for a dip adds \"deferred_dip\":true, no creep reason, no \"about\"");
    wr = (profile_exec_weak_release_t){.zone = -1, .lb_deferred = true, .lb_wait = true, .lb_zone = 0, .lb_why = 3};
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(o > 0 && strstr(buf, "deferred_dip") == NULL, "G4SAG-WAIT: the dip wait is over (lb_dip false): no \"deferred_dip\" key, whatever lb_why says");
    wr = (profile_exec_weak_release_t){.zone = 1, .mask = 0x2, .reason = 1};
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(o > 0 && strstr(buf, "deferred") == NULL, "LEADBACK: no deferral, no \"deferred\" key (older pages see no change)");
    wr = (profile_exec_weak_release_t){.zone = 2, .mask = 0x4, .reason = 2, .held_s = 60.0f, .e = 1.2f, .s = NAN};
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"reason\":\"backstop\"") != NULL && strstr(buf, "\"s\":-1.000") != NULL, "backstop reason named; unavailable S is -1");
    wr = (profile_exec_weak_release_t){.zone = -1};
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"zone\":-1") != NULL && strstr(buf, "\"reason\":\"none\"") != NULL, "no release: zone -1, reason none");
    wr = (profile_exec_weak_release_t){.zone = 2, .mask = 0x4, .reason = 4, .held_s = 0.0f, .e = NAN, .s = NAN};
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"zone\":2") != NULL && strstr(buf, "\"reason\":\"drift_end\"") != NULL, "finshort: reason 4 is named drift_end with the zone");
    wr = (profile_exec_weak_release_t){.zone = 0, .mask = 0, .reason = 5, .held_s = 0.0f, .e = 1043.4f, .s = 1038.2f};
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"zone\":0") != NULL && strstr(buf, "\"reason\":\"j7_end\"") != NULL && strstr(buf, "\"e\":1043.400,\"s\":1038.200") != NULL, "onezone1a: reason 5 is named j7_end with the zone and the two temperatures");
    wr = (profile_exec_weak_release_t){.zone = 1, .mask = 0, .reason = 6, .held_s = 0.0f, .e = 1052.5f, .s = NAN};
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"zone\":1") != NULL && strstr(buf, "\"reason\":\"plateau_end\"") != NULL && strstr(buf, "\"e\":1052.500") != NULL, "G4CLIMB: reason 6 is named plateau_end with the zone and the zone reading");
    wr.reason = 7;
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"reason\":\"heatwork_end\"") != NULL && strstr(buf, "\"zone\":1") != NULL && strstr(buf, "\"e\":1052.500") != NULL, "STALLEND: reason 7 is named heatwork_end with the zone and the zone reading");
    wr.reason = 8;
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"reason\":\"overfire_end\"") != NULL, "LEADBACK M2: reason 8 is named overfire_end");
    wr.reason = 9;
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"reason\":\"slow_end\"") != NULL, "LEADBACK M2: reason 9 is named slow_end");
    wr.reason = 10;
    wr.mask = 6;
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"reason\":\"tclost_end\"") != NULL && strstr(buf, "\"mask\":6") != NULL, "TCTWO-ALONE: reason 10 is named tclost_end and carries the lost zones as its mask");
    wr.reason = 11;
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"reason\":\"glaze_end\"") != NULL, "GLAZEHOLD-G1: reason 11 is named glaze_end");
    wr.reason = 12;
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"reason\":\"limit_end\"") != NULL, "TIMELIMIT: reason 12 is named limit_end");
    wr.reason = 13;
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"reason\":\"limit_cool_end\"") != NULL, "TIMELIMIT: reason 13 is named limit_cool_end");
    wr.reason = 14;
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"reason\":\"none\"") != NULL, "the first unknown code after limit_cool_end maps to none");
    wr.reason = 99;
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "\"reason\":\"none\"") != NULL, "an unknown reason code maps to none");
    wr = (profile_exec_weak_release_t){.zone = -1, .hold_heat_end_s = 360};
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, ",\"hold_heat_end_s\":360}") != NULL, "a peak hold that ended on heat work reports its seconds from the first arrival");
    wr.hold_heat_end_s = 0;
    o = dashboard_exec_append_weak_release_json(buf, sizeof buf, 0, &wr);
    buf[o] = '\0';
    TEST_CHECK(strstr(buf, "hold_heat_end_s") == NULL, "no heat-work end: the key is absent");
    char tiny[8];
    TEST_CHECK(dashboard_exec_append_weak_release_json(tiny, sizeof tiny, 3, &wr) == 3, "a too-small buffer leaves the offset unchanged");
}

/* ---- GET /api/firing_history: the stored cone-check summaries ride along as "tc_runs" (WP10) ---- */
static const char *f_query = "profile_id=3";
static size_t f_hist_n = 2;
esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *buf, size_t len)
{
    (void)r;
    snprintf(buf, len, "%s", f_query);
    return ESP_OK;
}
esp_err_t httpd_query_key_value(const char *qry, const char *key, char *val, size_t len)
{
    char k[24];
    snprintf(k, sizeof(k), "%s=", key);
    const char *p = strstr(qry, k);
    if (!p) return ESP_ERR_NOT_FOUND;
    snprintf(val, len, "%s", p + strlen(k));
    return ESP_OK;
}
size_t profile_executor_get_firing_history(uint8_t id, profile_firing_run_record_t *out, size_t max)
{
    (void)id;
    size_t n = f_hist_n < max ? f_hist_n : max;
    memset(out, 0, n * sizeof(*out));
    for (size_t i = 0; i < n; i++) out[i].run_started_unix_s = (uint32_t)(1111u * (i + 1u));
    return n;
}
size_t dashboard_format_firing_history_json(char *json, size_t cap, uint8_t id, const profile_firing_run_record_t *r, size_t n)
{
    (void)r; (void)n;
    return (size_t)snprintf(json, cap, "{\"profile_id\":%u,\"runs\":[]}", (unsigned)id);
}
static int f_ring_loads;
witness_run_ring_t *witness_run_store_load(void)
{
    f_ring_loads++;
    return calloc(1, sizeof(witness_run_ring_t));
}
bool witness_run_ring_find(const witness_run_ring_t *r, uint8_t id, uint32_t started, witness_tc_sum_t *out)
{
    (void)r;
    if (id != 3u || started != 2222u) return false; /* only the second run has a stored summary */
    memset(out, 0, sizeof(*out));
    return true;
}
size_t witness_run_store_items_json(const witness_tc_sum_t *run, char *out, size_t cap)
{
    (void)run;
    return (size_t)snprintf(out, cap, "[{\"zone\":1}]");
}
static void test_firing_history_tc_runs(void)
{
    TEST_SECTION("GET /api/firing_history appends tc_runs for the runs that have a stored cone-check summary");
    f_hist_n = 2;
    s_sends = 0;
    f_ring_loads = 0;
    TEST_CHECK(firing_history_get_handler(NULL) == ESP_OK && s_sends == 1, "answered");
    TEST_CHECK(f_ring_loads == 1, "the ring is loaded once per request, not once per record");
    TEST_CHECK(strcmp(s_reply, "{\"profile_id\":3,\"runs\":[],\"tc_runs\":[{\"run_started_unix_s\":2222,\"tc_run\":[{\"zone\":1}]}]}") == 0,
               "the run with a stored summary is listed by its start time; the one without is not; the object stays well formed");
    f_hist_n = 0;
    s_sends = 0;
    firing_history_get_handler(NULL);
    TEST_CHECK(strcmp(s_reply, "{\"profile_id\":3,\"runs\":[],\"tc_runs\":[]}") == 0, "no runs: an empty tc_runs, still well formed");
    f_hist_n = 1; /* only the run WITHOUT a summary */
    s_sends = 0;
    firing_history_get_handler(NULL);
    TEST_CHECK(strcmp(s_reply, "{\"profile_id\":3,\"runs\":[],\"tc_runs\":[]}") == 0, "a run with no stored summary adds nothing");
}

/* ---- GET /api/profile_plan: start_planned_s (LEFTOVERS-1) ---- */
bool profiles_http_get(uint8_t id, profile_t *out)
{
    (void)id;
    memset(out, 0, sizeof(*out));
    out->segment_count = 1;
    out->segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    out->segments[0].target_c = 1020.0f;
    out->segments[0].ramp_c_per_hr = 100.0f; /* from 20 C: 10 h = 36000 s */
    return true;
}
static void test_profile_plan_start_planned(void)
{
    TEST_SECTION("GET /api/profile_plan carries start_planned_s: the plan from the present kiln temperature (LEFTOVERS-1)");
    f_query = "id=3";
    memset(&f_exec_st, 0, sizeof(f_exec_st));
    f_exec_st.state = PROFILE_EXEC_IDLE;
    f_start_plan_s = 18000; /* a hot kiln: 5 h left */
    s_sends = 0;
    TEST_CHECK(profile_plan_get_handler(NULL) == ESP_OK && s_sends == 1, "answered");
    TEST_CHECK(strstr(s_reply_big, "\"total_planned_s\":5880,\"start_planned_s\":18000,") != NULL, "idle: the cold plan and the shorter plan from the present temperature, side by side");
    f_start_plan_s = -1;
    profile_plan_get_handler(NULL);
    TEST_CHECK(strstr(s_reply_big, "\"start_planned_s\":null,") != NULL, "not known: null, never a made-up number");
    f_start_plan_s = 18000;
    f_exec_st.state = PROFILE_EXEC_DONE; /* after a firing: the state stays done, and a hot start follows */
    f_exec_st.profile_id = 3;
    f_exec_st.run_start_c = 20.0f;
    profile_plan_get_handler(NULL);
    TEST_CHECK(strstr(s_reply_big, "\"start_planned_s\":18000,") != NULL, "done: the plan from the present temperature");
    f_exec_st.state = PROFILE_EXEC_FAULTED;
    profile_plan_get_handler(NULL);
    TEST_CHECK(strstr(s_reply_big, "\"start_planned_s\":18000,") != NULL, "faulted: the plan from the present temperature");
    f_exec_st.state = PROFILE_EXEC_PAUSED;
    profile_plan_get_handler(NULL);
    TEST_CHECK(strstr(s_reply_big, "\"start_planned_s\":5880,") != NULL, "paused: the run's own figure");
    f_exec_st.state = PROFILE_EXEC_RUNNING;
    f_exec_st.profile_id = 3;
    f_exec_st.run_start_c = 20.0f;
    f_start_plan_s = 18000;
    profile_plan_get_handler(NULL);
    TEST_CHECK(strstr(s_reply_big, "\"total_planned_s\":5880,\"start_planned_s\":5880,") != NULL, "a firing in progress: the run's own figure, the live reading is not asked");
}

static void set_seg(profile_segment_t *g, float target_c, float rate_c_per_hr, uint32_t dwell_min)
{
    memset(g, 0, sizeof(*g));
    g->target_c = target_c;
    g->ramp_c_per_hr = rate_c_per_hr;
    g->dwell_min = dwell_min;
}

static void test_plan_exec_fields_autotune(void)
{
    TEST_SECTION("dashboard_plan_exec_fields: open-dwell autotune reports the engine estimate; normal profiles unchanged");
    static profile_exec_status_t st;
    int64_t total, rem;
    uint32_t el;
    bool est;
    memset(&st, 0, sizeof(st));
    st.state = PROFILE_EXEC_RUNNING;
    st.total_elapsed_s = 1000;
    st.profile_id = PROFILE_EXEC_AT_PROFILE_ID;
    st.segment_count = 1; st.target_c = 20.0f;
    set_seg(&st.segments[0], 400.0f, 600.0f, 60); /* 5880 s from 20 C */

    f_at_est = 46228.0f; /* known plan wins even if an estimate exists */
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 5880 && total == 6880 && est, "normal profile: remaining from the plan, total = elapsed + remaining");

    set_seg(&st.segments[0], 400.0f, 600.0f, PROFILE_EXEC_AT_OPEN_DWELL_MIN); /* open dwell: plan unknown, engine estimate used */
    f_at_est = 46228.0f;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 46228 && total == 47228 && est && el == 1000, "autotune run: remaining = engine est_remaining_s, total = elapsed + remaining");

    f_at_est = -1.0f; /* no all-zones run */
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(total == -1 && rem == -1 && !est, "unknown plan and no engine run stays unknown");

    f_at_est = 0.0f; /* run in progress, no estimate yet: remaining 0, still an estimate */
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 0 && total == 1000 && est, "all-zones run with estimate 0 reports remaining 0 (estimate), not unknown");

    st.profile_id = 3; f_at_est = 46228.0f; /* not the autotune pseudo-profile */
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == -1 && !est, "a stored profile never takes the engine estimate");
    st.profile_id = PROFILE_EXEC_AT_PROFILE_ID;

    st.state = PROFILE_EXEC_FAULTED; f_plan_total = -1; f_at_est = 46228.0f;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == -1 && !est, "faulted run never reports the estimate");
}

static void test_plan_exec_fields_remaining(void)
{
    TEST_SECTION("G4SAG-R1 M6: while a deferral lasts the remaining time counts the measured climb from the reading to the peak, then the rest of the plan");
    {
        static profile_exec_status_t sd;
        int64_t tt, rr; uint32_t ee; bool es;
        memset(&sd, 0, sizeof(sd));
        set_seg(&sd.segments[0], 1222.0f, 100.0f, 10); /* ramp to the peak at 100 C/h, 10 min hold */
        set_seg(&sd.segments[1], 100.0f, 200.0f, 0);   /* then down */
        sd.segment_count = 2; sd.state = PROFILE_EXEC_RUNNING; sd.profile_id = 3; sd.segment_index = 0; sd.dwelling = false; sd.target_c = 1112.8f; sd.total_elapsed_s = 36000;
        f_defer_rate = 0.0f;
        dashboard_plan_exec_fields(&sd, &tt, &ee, &rr, &es);
        TEST_CHECK(rr == 24727 && es, "no deferral: the plan from the setpoint (109.2 C at 100 C/h, 10 min, 1122 C at 200 C/h = 20196 s) -- the setpoint runs ahead of the kiln");
        f_defer_rate = 18.0f; f_defer_peak = 1222.0f; f_defer_reading = 1020.0f;
        dashboard_plan_exec_fields(&sd, &tt, &ee, &rr, &es);
        TEST_CHECK(rr == (int64_t)(202.0f / 18.0f * 3600.0f + 0.5f) + 600 + 20196 && tt == 36000 + rr, "deferral: 202 C at the measured 18 C per hour (40400 s), the 10 min hold, the rest of the plan; the total follows");
        profile_plan_point_t pts[8];
        float left = 0.0f; bool known = false;
        size_t n = profile_plan_remaining_slow(sd.segments, 2, 0, false, 1112.8f, 0.0f, pts, 8, &left, &known, 0.0f, 18.0f, 1222.0f, 1020.0f);
        TEST_CHECK(n == 4 && pts[0].t == 0.0f && pts[0].c == 1020.0f && pts[1].c == 1222.0f && fabsf(pts[1].t - 40400.0f) < 1.0f && pts[2].c == 1222.0f && fabsf(pts[2].t - 41000.0f) < 1.0f && pts[3].c == 100.0f && known && fabsf(left - 61196.0f) < 2.0f,
                   "the points (the cost estimate's input): the reading, the peak at the measured pace, the hold, the fall; known");
        n = profile_plan_remaining_slow(sd.segments, 2, 0, true, 1222.0f, 300.0f, pts, 8, &left, &known, 0.0f, 18.0f, 1222.0f, 1020.0f);
        TEST_CHECK(fabsf(left - (40400.0f + 300.0f + 20196.0f)) < 2.0f, "dwelling at the arrival gate with the reading under the peak: the climb first, then the rest of the dwell and the fall");
        n = profile_plan_remaining_slow(sd.segments, 2, 0, false, 1112.8f, 0.0f, pts, 8, &left, &known, 0.0f, 18.0f, 1222.0f, 1230.0f);
        TEST_CHECK(fabsf(left - (3931.0f + 600.0f + 20196.0f)) < 2.0f, "a reading at or over the peak: the plan alone");
        n = profile_plan_remaining_slow(sd.segments, 2, 0, false, 1112.8f, 0.0f, pts, 8, &left, &known, 0.0f, NAN, 1222.0f, 1020.0f);
        TEST_CHECK(fabsf(left - (3931.0f + 600.0f + 20196.0f)) < 2.0f, "a non-finite rate: the plan alone");
        (void)n;
        f_defer_rate = 0.0f;
    }
    TEST_SECTION("dashboard_plan_exec_fields: remaining time is the plan from the present setpoint (PLAN-LEFT)");
    static profile_exec_status_t st;
    int64_t total, rem;
    uint32_t el;
    bool est;
    /* seg0 20 -> 400 C at 600 C/h (2280 s) then 60 min hold; seg1 400 -> 700 C at 300 C/h (3600 s) then 30 min hold.
     * Full plan from 20 C = 5880 + 5400 = 11280 s. */
    memset(&st, 0, sizeof(st));
    set_seg(&st.segments[0], 400.0f, 600.0f, 60);
    set_seg(&st.segments[1], 700.0f, 300.0f, 30);
    st.segment_count = 2;
    st.state = PROFILE_EXEC_RUNNING;
    st.profile_id = 3;
    f_plan_total = 11280; f_at_est = -1.0f;

    st.segment_index = 0; st.dwelling = false; st.target_c = 20.0f; st.total_elapsed_s = 0;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 11280 && total == 11280 && est, "plain firing just started: remaining is the whole plan");

    /* 30 min ramp-lock wait: the shared setpoint sat at 320 C for 1800 s; elapsed 3600 s. Old figure: 11280 - 3600 = 7680. */
    st.target_c = 320.0f; st.total_elapsed_s = 3600;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 9480 && total == 3600 + 9480 && el == 3600 && est, "after a 30 min ramp-lock wait the remaining time did not shrink while waiting (9480, was 7680)");

    /* mid-hold: 1200 s of the 3600 s hold left, elapsed 4680 s */
    st.dwelling = true; st.target_c = 400.0f; st.dwell_remaining_s = 1200; st.total_elapsed_s = 4680;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 6600, "mid-hold: dwell remainder plus every later segment");

    /* resumed after power loss: elapsed counter restarted at 100 s, setpoint 500 C in segment 1. Old figure: 11180. */
    st.segment_index = 1; st.dwelling = false; st.target_c = 500.0f; st.total_elapsed_s = 100;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 4200, "resumed after power loss: 2400 s of ramp + 1800 s hold (was 11180)");

    /* last segment, in its hold with 600 s left */
    st.dwelling = true; st.target_c = 700.0f; st.dwell_remaining_s = 600; st.total_elapsed_s = 10680;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 600 && total == 11280, "last segment: only the hold left");

    /* one-zone kiln / one-segment plan: 20 -> 400 C at 600 C/h, 60 min hold = 5880 s */
    st.segment_count = 1; st.segment_index = 0; st.dwelling = false; st.target_c = 20.0f; st.total_elapsed_s = 0;
    f_plan_total = 5880;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 5880, "single-segment plan, just started");

    /* PLAN-LEFT review: the last hold was extended 30 min by a cone look; the run is 240 s into ramp 2 at 420 C. The stored plan
     * would put the end 30 min early; the live segment table (hold 60 min) gives 3360 s of ramp + 3600 s of hold. */
    st.segment_count = 2; st.state = PROFILE_EXEC_RUNNING;
    set_seg(&st.segments[0], 400.0f, 600.0f, 60);
    set_seg(&st.segments[1], 700.0f, 300.0f, 60); /* hold extended from 30 to 60 min */
    st.segment_index = 1; st.dwelling = false; st.target_c = 420.0f; st.total_elapsed_s = 6120;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 3360 + 3600 && total == 6120 + 3360 + 3600, "extended last hold: remaining uses the live segment table (3360 s ramp + 3600 s hold)");

    /* cooling segment: 700 -> 200 C at 250 C/h = 7200 s, no hold */
    st.segment_count = 1; st.segment_index = 0; st.target_c = 700.0f; st.total_elapsed_s = 0;
    set_seg(&st.segments[0], 200.0f, 250.0f, 0);
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 7200, "cooling segment: the ramp down counts");

    /* zero-rate first segment already passed (we are dwelling in segment 1): known; one still ahead: unknown */
    st.segment_count = 2; st.segment_index = 1; st.dwelling = true; st.target_c = 400.0f; st.dwell_remaining_s = 600; st.total_elapsed_s = 5000;
    set_seg(&st.segments[0], 100.0f, 0.0f, 0);
    set_seg(&st.segments[1], 400.0f, 600.0f, 60);
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 600 && est && total == 5600, "a zero-rate segment already finished does not make the time unknown");
    st.segment_index = 0; st.dwelling = false; st.target_c = 20.0f;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == -1 && total == -1 && !est, "a zero-rate segment still ahead keeps the time unknown");
    set_seg(&st.segments[0], 100.0f, 100.0f, 0);
    set_seg(&st.segments[1], 400.0f, 600.0f, PROFILE_EXEC_AT_OPEN_DWELL_MIN);
    st.segment_index = 1; st.dwelling = true; /* an open dwell as the segment being held is still ahead */
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == -1 && !est, "an open-ended dwell ahead keeps the time unknown");
    st.segment_index = 0; st.dwelling = false; st.target_c = 20.0f;
    set_seg(&st.segments[1], 400.0f, 600.0f, 0);
    st.segment_count = 1;

    /* FAULTED: no remaining; the total stays the full plan so the bar keeps its place */
    st.state = PROFILE_EXEC_FAULTED; f_plan_total = 5880; st.total_elapsed_s = 1140;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == -1 && total == 5880 && !est, "faulted: remaining unknown, the bar keeps the full-plan total");

    /* PAUSED uses the same calculation; DONE stays 0 */
    st.state = PROFILE_EXEC_RUNNING; set_seg(&st.segments[0], 400.0f, 600.0f, 60); f_plan_total = 5880;
    st.state = PROFILE_EXEC_PAUSED; st.target_c = 210.0f; st.total_elapsed_s = 1140;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 5880 - 1140 && est, "paused at the plan's own setpoint: same as plan minus elapsed");
    st.state = PROFILE_EXEC_DONE;
    dashboard_plan_exec_fields(&st, &total, &el, &rem, &est);
    TEST_CHECK(rem == 0 && !est && total == 1140 && el == 1140, "done: remaining 0 and the total is the elapsed time (the bar must not fall back)");
}

static void test_history_csv_shape(void)
{
    TEST_SECTION("GET /api/history.csv: old columns keep name and position, measured temperature, lead columns appended");
    memset(f_hist, 0, sizeof(f_hist));
    f_hist_n = 2;
    f_hist[0].elapsed_s = 30; f_hist[0].desired_c = 100.0f; f_hist[0].zone_mask = 3;
    f_hist[0].actual_c[0] = 98.0f; f_hist[0].lead_c[0] = 4.25f; f_hist[0].duty[0] = 0.5f;
    f_hist[0].actual_c[1] = 90.5f; f_hist[0].lead_c[1] = -1.5f; f_hist[0].duty[1] = 0.25f; f_hist[0].guard[1] = 2;
    f_hist[0].actual_c[2] = NAN; f_hist[0].lead_c[2] = NAN; f_hist[0].duty[2] = NAN;
    f_hist[1] = f_hist[0]; f_hist[1].elapsed_s = 60;
    s_csv_len = 0; s_csv[0] = 0;
    httpd_req_t req; memset(&req, 0, sizeof(req));
    TEST_CHECK(history_csv_get_handler(&req) == ESP_OK, "handler ok");
    const char *hdr = "elapsed_s,desired_c,z0_actual_c,z0_duty,z0_guard,z1_actual_c,z1_duty,z1_guard,z2_actual_c,z2_duty,z2_guard,zone_mask,"
                      "z0_lead_c,z1_lead_c,z2_lead_c\n";
    TEST_CHECK(strncmp(s_csv, hdr, strlen(hdr)) == 0, "header: every old column first and in order, lead columns last");
    const char *row0 = s_csv + strlen(hdr);
    TEST_CHECK(strncmp(row0, "30,100.00,98.00,0.500,0,90.50,0.250,2,", 38) == 0, "row: z<N>_actual_c is the stored measured value, old fields unchanged");
    const char *tail = strstr(row0, ",3,4.25,-1.50,");
    TEST_CHECK(tail != NULL, "row: zone_mask 3 then the lead columns 4.25, -1.50");
    int commas = 0; for (const char *c = row0; *c && *c != '\n'; c++) commas += (*c == ',');
    TEST_CHECK(commas == 14, "row: 15 fields (2 + 3*3 + zone_mask + 3 leads)");
    TEST_CHECK(strstr(row0, "\n60,") != NULL, "second row follows");
}

static const char *hdr_of(const char *k)
{
    for (int i = 0; i < s_hdr_n; i++) if (strcmp(s_hdr_k[i], k) == 0) return s_hdr_v[i];
    return NULL;
}

static void test_history_csv_whole(void)
{
    TEST_SECTION("GET /api/history.csv?whole=1: the whole-firing log, same columns plus phase, headers; without the parameter the ring export is unchanged");
    static const char *want_hdr = "elapsed_s,desired_c,z0_actual_c,z0_duty,z0_guard,z1_actual_c,z1_duty,z1_guard,z2_actual_c,z2_duty,z2_guard,zone_mask,"
                                  "z0_lead_c,z1_lead_c,z2_lead_c,phase\n";
    memset(&f_ksnap, 0, sizeof(f_ksnap));
    f_ksnap.valid = true; f_ksnap.firing = true; f_ksnap.closed = true;
    f_ksnap.epoch = 123456789012ull; f_ksnap.interval_s = 120u; f_ksnap.age_s = 5000u; f_ksnap.count = 5u;
    const uint8_t ph[5] = { KTL_PH_IDLE, KTL_PH_FIRING, KTL_PH_AUTOTUNE, KTL_PH_RELAY_CHECK, KTL_PH_COOLING };
    for (uint32_t i = 0; i < 5u; i++) {
        ktl_row_clear(&f_ksnap.row[i]);
        f_ksnap.row[i].phase = ph[i];
        f_ksnap.row[i].z_dc[0] = ktl_pack(100.0f + (float)i); f_ksnap.row[i].z_dc[1] = KTL_GAP; f_ksnap.row[i].z_dc[2] = ktl_pack(50.5f);
        f_ksnap.row[i].duty[0] = (uint8_t)(10u * i); f_ksnap.row[i].w[0] = 1; f_ksnap.row[i].guard[2] = (uint8_t)i; f_ksnap.row[i].zmask = 5;
        f_ksnap.temp_dc[i] = ktl_pack(100.0f + (float)i);
        f_ksnap.set_dc[i] = (i == 4u) ? KTL_GAP : ktl_pack(200.0f + (float)i);
    }
    f_ksnap.row[2].phase = KTL_PH_NONE; /* a missed slot carries the phase before it */
    f_query = "whole=1";
    s_csv_len = 0; s_csv[0] = 0; s_hdr_n = 0;
    httpd_req_t req; memset(&req, 0, sizeof(req));
    TEST_CHECK(history_csv_get_handler(&req) == ESP_OK, "handler ok");
    TEST_CHECK(strncmp(s_csv, want_hdr, strlen(want_hdr)) == 0, "header: the ring export's columns in order, then phase");
    TEST_CHECK(hdr_of("X-Kiln-Log-Epoch") && strcmp(hdr_of("X-Kiln-Log-Epoch"), "123456789012") == 0, "X-Kiln-Log-Epoch");
    TEST_CHECK(hdr_of("X-Kiln-Log-Interval") && strcmp(hdr_of("X-Kiln-Log-Interval"), "120") == 0, "X-Kiln-Log-Interval");
    TEST_CHECK(hdr_of("X-Kiln-Log-Closed") && strcmp(hdr_of("X-Kiln-Log-Closed"), "1") == 0, "X-Kiln-Log-Closed");
    TEST_CHECK(hdr_of("X-Kiln-Log-Age") && strcmp(hdr_of("X-Kiln-Log-Age"), "5000") == 0, "X-Kiln-Log-Age");
    for (int i = 0; i < s_hdr_n; i++) TEST_CHECK(strcmp(s_hdr_ptr[i], s_hdr_v[i]) == 0 || strncmp(s_hdr_k[i], "X-Kiln", 6) != 0, "header values are still the same text after the call");
    const char *r0 = s_csv + strlen(want_hdr);
    static const char *w0 = "0,200.00,100.00,0.000,0,nan,nan,0,50.50,nan,0,5,nan,nan,nan,0\n";
    TEST_CHECK(strncmp(r0, w0, strlen(w0)) == 0, "row 0: elapsed from the epoch start, gap zone and no duty print nan, phase 0");
    TEST_CHECK(strstr(r0, "\n240,202.00,102.00,0.200,0,nan,nan,0,50.50,nan,2,5,nan,nan,nan,1\n") != NULL, "row 2: elapsed 240, duty 20 % as 0.200, a missed slot repeats the phase before it");
    TEST_CHECK(strstr(r0, "\n360,203.00,103.00,0.300,0,nan,nan,0,50.50,nan,3,5,nan,nan,nan,3\n") != NULL, "row 3: relay check phase");
    TEST_CHECK(strstr(r0, "\n480,nan,104.00,0.400,0,nan,nan,0,50.50,nan,4,5,nan,nan,nan,4\n") != NULL, "row 4: no setpoint prints nan, cooling phase 4");
    int rows = 0; for (const char *c = s_csv; *c; c++) rows += (*c == '\n');
    TEST_CHECK(rows == 6, "header + 5 rows");
    /* an empty log */
    memset(&f_ksnap, 0, sizeof(f_ksnap));
    s_csv_len = 0; s_csv[0] = 0; s_hdr_n = 0;
    TEST_CHECK(history_csv_get_handler(&req) == ESP_OK && strcmp(s_csv, want_hdr) == 0 && strcmp(hdr_of("X-Kiln-Log-Epoch"), "0") == 0, "no epoch yet: the header line only, epoch 0");
    /* out of memory: 500 as the ring export */
    s_status = 0; s_hdr_n = 0;
    persist_scratch_test_fail_size = sizeof(history_whole_t); persist_scratch_test_fail_nth = 1; persist_scratch_test_seen = 0;
    TEST_CHECK(history_csv_get_handler(&req) == ESP_OK && s_status == 500, "out of memory answers 500");
    persist_scratch_test_fail_nth = 0;
    /* other values and no parameter: the ring export, byte for byte as before */
    f_query = "whole=0";
    memset(f_hist, 0, sizeof(f_hist)); f_hist_n = 1; f_hist[0].elapsed_s = 30; f_hist[0].zone_mask = 1;
    s_csv_len = 0; s_csv[0] = 0; s_hdr_n = 0;
    TEST_CHECK(history_csv_get_handler(&req) == ESP_OK && strstr(s_csv, "z2_lead_c\n30,") != NULL && strstr(s_csv, "phase") == NULL && hdr_of("X-Kiln-Log-Epoch") == NULL,
               "whole=0: the ring export (no phase column, no log headers)");
    f_query = "profile_id=3";
}

static void test_profile_exec_hold_fields(void)
{
    TEST_SECTION("GET /api/profile_exec: the autotune hold's latest end and testing time are read for the autotune pseudo-profile only, in this order");
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    memset(&f_exec_st, 0, sizeof(f_exec_st));
    f_exec_st.state = PROFILE_EXEC_RUNNING;
    f_exec_st.segment_count = 1;
    f_hold_max = 7320u;     /* different values: a swap of the two fields in the document is seen */
    f_hold_need = 3115u;
    f_az_active = true;
    f_exec_st.profile_id = PROFILE_EXEC_AT_PROFILE_ID;
    f_hold_reads = 0;
    s_reply_big[0] = 0;
    (void)profile_exec_status_get_handler(&req);
    TEST_CHECK(f_hold_reads == 1 && strstr(s_reply_big, ",\"autotune_active\":true,\"at_hold_max_left_s\":7320,\"at_relay_need_s\":3115,") != NULL,
               "autotune profile (255): the handler reads the engine's hold times once and the document carries autotune_active, at_hold_max_left_s 7320 and at_relay_need_s 3115 in that order");
    TEST_CHECK(strstr(s_reply_big, "\"runs\":[0,3600,1,600],\"at_test_c\":null,") != NULL, "COOLING M1/M3: the run list is published as received and an autotune without a known test temperature says null");
    f_at_test_c = 812.5f;
    s_reply_big[0] = 0;
    (void)profile_exec_status_get_handler(&req);
    TEST_CHECK(strstr(s_reply_big, "\"at_test_c\":812.5,") != NULL, "COOLING M3: the autotune's test temperature is published in C");
    f_warm_hold = true;
    s_reply_big[0] = 0;
    (void)profile_exec_status_get_handler(&req);
    TEST_CHECK(strstr(s_reply_big, "\"at_warmup_hold\":true,") != NULL, "ATCANDLE-L5: the autotune's candle warm-up hold is published when the engine says so");
    f_exec_st.profile_id = 3;
    s_reply_big[0] = 0;
    (void)profile_exec_status_get_handler(&req);
    TEST_CHECK(strstr(s_reply_big, "at_warmup_hold") == NULL, "ATCANDLE-L5: a normal firing never carries it, whatever the engine holds");
    f_warm_hold = false;
    {   /* FSNOTICE-REBOOT: the stored line only while the executor is idle and no autotune relay phase drives the relays */
        const profile_exec_state_t sv = f_exec_st.state; const bool sv_az = f_az_active;
        f_boot_fs = true; f_az_active = false;
        s_reply_big[0] = 0; (void)profile_exec_status_get_handler(&req);
        TEST_CHECK(strstr(s_reply_big, "boot_fs") == NULL, "FSNOTICE-REBOOT: not while a run is live");
        f_exec_st.state = PROFILE_EXEC_IDLE;
        s_reply_big[0] = 0; (void)profile_exec_status_get_handler(&req);
        TEST_CHECK(strstr(s_reply_big, "\"boot_fs\":{\"reason\":\"overfire_end\",\"mask\":1}") != NULL, "FSNOTICE-REBOOT: published while idle");
        f_az_active = true;
        s_reply_big[0] = 0; (void)profile_exec_status_get_handler(&req);
        TEST_CHECK(strstr(s_reply_big, "boot_fs") == NULL, "FSNOTICE-REBOOT: not in the autotune relay phase (executor idle, relays driven)");
        f_az_active = false; f_at_single = true;
        s_reply_big[0] = 0; (void)profile_exec_status_get_handler(&req);
        TEST_CHECK(strstr(s_reply_big, "boot_fs") == NULL, "FSNOTICE-REBOOT: not during a single-zone autotune");
        f_at_single = false;
        f_exec_st.state = sv; f_az_active = sv_az; f_boot_fs = false;
    }
    s_reply_big[0] = 0;
    (void)profile_exec_status_get_handler(&req);
    TEST_CHECK(strstr(s_reply_big, "\"at_test_c\":null,") != NULL, "COOLING M3: a normal firing has no test temperature (not read from the engine)");
    f_at_test_c = NAN;
    f_exec_st.profile_id = 3;
    f_hold_reads = 0;
    s_reply_big[0] = 0;
    (void)profile_exec_status_get_handler(&req);
    TEST_CHECK(f_hold_reads == 0 && strstr(s_reply_big, "\"at_hold_max_left_s\":0,\"at_relay_need_s\":0,") != NULL, "a normal profile (3): the hold times are not read and the document carries 0 and 0, whatever the engine holds");
    {   /* the LCD bar (review L1): one figure, the latest end plus the testing, whether the engine's earliest end is below or above it */
        static profile_exec_status_t bst;
        int64_t total, rem;
        uint32_t el;
        bool est;
        memset(&bst, 0, sizeof(bst));
        bst.state = PROFILE_EXEC_RUNNING;
        bst.total_elapsed_s = 1000;
        bst.profile_id = PROFILE_EXEC_AT_PROFILE_ID;
        bst.segment_count = 1;
        bst.target_c = 20.0f;
        bst.segments[0].target_c = 400.0f; bst.segments[0].ramp_c_per_hr = 600.0f; bst.segments[0].dwell_min = PROFILE_EXEC_AT_OPEN_DWELL_MIN;
        f_hold_max = 6000u; f_hold_need = 600u;
        f_at_est = 4500.0f;
        dashboard_plan_exec_fields_bar(&bst, &total, &el, &rem, &est);
        TEST_CHECK(rem == 6600 && total == 7600, "bar: the earliest end under the latest end: the bar shows the latest end plus the testing");
        f_at_est = 14400.0f;
        dashboard_plan_exec_fields_bar(&bst, &total, &el, &rem, &est);
        TEST_CHECK(rem == 6600 && total == 7600, "bar: an earliest end ABOVE the latest end is capped at it (never 4 h left against a latest end of 1 h 50 min)");
        f_hold_max = 0u;
        dashboard_plan_exec_fields_bar(&bst, &total, &el, &rem, &est);
        TEST_CHECK(rem == 14400, "bar: outside the hold (no hold figure) the engine's estimate stands");
        f_at_est = -1.0f;
    }
    f_az_active = false;
    f_hold_max = f_hold_need = 0u;
}

/* WEBUNIT-2: the guard's fault cause, as thermal_guard.c writes it (marked, Celsius), through the real status route: JSON as sent. */
static void test_fault_cause_follows_the_chosen_unit(void)
{
    TEST_SECTION("GET /api/profile_exec: fault_reason reads in the chosen unit, JSON as sent, no marker byte and no field name");
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    memset(&f_exec_st, 0, sizeof(f_exec_st));
    f_exec_st.state = PROFILE_EXEC_FAULTED;
    f_exec_st.segment_count = 1;
    f_exec_st.profile_id = 3;
    f_az_active = false;
    snprintf(f_exec_st.fault_reason, sizeof(f_exec_st.fault_reason), "%.1f" UT_ABS " >= Max temp %.1f" UT_ABS " and rising %.2f" UT_DELTA "/min", 1400.0, 1300.0, 2.5);
    kiln_json_fahrenheit = 1;
    s_reply_big[0] = 0;
    (void)profile_exec_status_get_handler(&req);
    TEST_CHECK(strstr(s_reply_big, "\"fault_reason\":\"2552.0F >= Max temp 2372.0F and rising 4.50F/min\"") != NULL,
               "F: 1400 C / 1300 C read 2552.0F / 2372.0F, the rate 4.50F/min (no +32)");
    TEST_CHECK(strchr(s_reply_big, '\x01') == NULL && strchr(s_reply_big, '\x02') == NULL && strstr(s_reply_big, "\\u0001") == NULL &&
                   strstr(s_reply_big, "\\u0002") == NULL && strstr(s_reply_big, "max_temp_c") == NULL,
               "F: no marker byte or escape in the JSON as sent, no field name");
    kiln_json_fahrenheit = 0;
    s_reply_big[0] = 0;
    (void)profile_exec_status_get_handler(&req);
    TEST_CHECK(strstr(s_reply_big, "\"fault_reason\":\"1400.0C >= Max temp 1300.0C and rising 2.50C/min\"") != NULL,
               "C: plain Celsius as before");
    TEST_CHECK(strchr(s_reply_big, '\x01') == NULL && strchr(s_reply_big, '\x02') == NULL && strstr(s_reply_big, "\\u0001") == NULL,
               "C: no marker byte or escape in the JSON as sent");
}

int main(void)
{
    test_fault_cause_follows_the_chosen_unit();
    test_history_csv_shape();
    test_history_csv_whole();
    test_profile_exec_hold_fields();
    test_plan_exec_fields_autotune();
    test_plan_exec_fields_remaining();
    test_firing_history_tc_runs();
    test_profile_plan_start_planned();
    test_safety_test_trip();
    test_weak_release_json();
    test_start_gates();
    test_start_body();
    test_stop_pause_resume();
    test_stop_keeps_fault_with_live_engine();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
