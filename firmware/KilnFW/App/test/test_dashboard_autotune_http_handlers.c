// Campaign 8 (autotune part): handler-level matrix for POST /api/autotune/{start,abort,accept},
// compiled from the REAL dashboard_autotune_http.c with the real system_mode_gate.c.
// The engine, readiness facts and danger_mode are fakes that COUNT calls, so every refusal is
// asserted as "engine never invoked" (module state), not just by the reply status.
//
// Findings recorded in docs/audits/HOST_TEST_CAMPAIGN_FINDINGS_2026-10-09.md.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_test_failures = 0;
int g_test_count = 0;

#include "test_common.h"

#define __attribute__(x)
/* host-test OOM injection into persist_scratch_alloc() */
#define KILNCTL_PERSIST_SCRATCH_TEST_HOOK
size_t persist_scratch_test_fail_size = 0;
int persist_scratch_test_fail_nth = 0;
int persist_scratch_test_seen = 0;
#include "../drivers/http/dashboard_autotune_http.c"

/* ---- fakes ---- */
void json_escape(const char *src, char *out, size_t cap)
{
    size_t o = 0;
    for (; src && *src && o + 2 < cap; src++) {
        if (*src == '"' || *src == '\\') out[o++] = '\\';
        out[o++] = *src;
    }
    out[o] = 0;
}
static readiness_gate_facts_t f_facts;
void readiness_gate_collect(readiness_gate_facts_t *out) { *out = f_facts; }
static bool f_danger;
bool danger_mode_active(void) { return f_danger; }
bool danger_mode_blocks_start(void) { return f_danger; }
bool watchdog_cfg_panic_disabled(void) { return false; }

static int f_abort_calls;
/* Decision 70 (A-L4): the readiness item the engine's refusal leaves behind (the suspect-TC latch), and the handler's clear before every start. */
static const char *f_item_on_refusal;
static const char *f_run_item;
const char *profile_executor_start_refusal_item(void) { return f_run_item; }
void profile_executor_start_refusal_clear(void) { f_run_item = NULL; }
void autotune_engine_abort(const char *reason) { (void)reason; f_abort_calls++; }
void autotune_engine_abort_operator(const char *reason) { (void)reason; f_abort_calls++; }
static bool f_active; static int f_dismiss_calls; static bool f_not_ready;
bool autotune_engine_is_active(void) { return f_active; }
static bool f_has_result;
az_dismiss_op_t autotune_engine_az_dismiss_op(bool nr)
{
    if (f_not_ready) return AZ_DISMISS_NOT_READY;
    if (nr && f_has_result) return AZ_DISMISS_HAS_RESULT;
    f_dismiss_calls++;
    return AZ_DISMISS_OK;
}
static int f_mode_refusals;
/* E6 fakes: the run-active probe, the all-zones start, the status scope and the tuned set. */
static bool f_profile_running, f_autotune_running;
void relay_authority_heat_run_active(bool *p, bool *a) { *p = f_profile_running; *a = f_autotune_running; }
static int f_all_calls;
static bool f_all_long = false; /* ATCANDLE1: the long_warmup choice the start handler passed */
static float f_all_t_test = -1.0f;
static bool f_all_result = true;
static const char *f_all_err = "";
static const char *f_all_warn = ""; /* AT-FIT: the warning text a successful start leaves in the caller's slot */
bool autotune_engine_run_all_opt(float t, bool long_warmup, char *err, size_t cap)
{
    f_all_calls++;
    f_all_long = long_warmup;
    f_all_t_test = t;
    if (!f_all_result) { snprintf(err, cap, "%s", f_all_err); if (f_item_on_refusal) f_run_item = f_item_on_refusal; }
    else snprintf(err, cap, "%s", f_all_warn);
    return f_all_result;
}
/* E5: the all-zones accept stand-in: result, status, zones written, mode-gate refusal. */
static int f_az_acc_calls;
static bool f_az_acc_result;
static az_accept_status_t f_az_acc_status = AZ_ACC_OK;
static uint32_t f_az_blocked;
static bool f_az_acc_gate, f_az_acc_readback, f_az_acc_residual;
static az_accept_info_t f_az_info;
bool autotune_engine_accept_allzones(autotune_az_accept_result_t *out)
{
    f_az_acc_calls++;
    memset(out, 0, sizeof(*out));
    out->status = f_az_acc_status;
    out->zones_written = f_az_acc_result ? 2 : 0;
    out->readback_warning = f_az_acc_readback;
    out->info = f_az_info;
    out->info.residual_coupling = f_az_acc_residual;
    out->blocked_flags = f_az_blocked;
    if (f_az_acc_gate) {
        out->refused_by_mode_gate = true;
        snprintf(out->mode_reason, sizeof(out->mode_reason), "%s", "a profile or autotune run is active -- zone writes refused");
    }
    return f_az_acc_result;
}
static autotune_engine_status_t f_status;
void autotune_engine_get_status(autotune_engine_status_t *out) { *out = f_status; }
bool autotune_engine_get_az_result(uint8_t z, az_result_t *out) { (void)z; if (out) memset(out, 0, sizeof(*out)); return true; }
bool autotune_az_t_test_bounds(float *d, float *l) { (void)d; (void)l; return false; }
void autotune_az_tuned_set(autotune_az_set_t *out) { memset(out, 0, sizeof(*out)); out->tuned_mask = 0x03u; }

/* ---- transport ---- */
static int s_status;
static char s_reply[512];
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) { (void)r; s_status = atoi(s); return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { (void)r; (void)t; return ESP_OK; }
esp_err_t httpd_resp_send(httpd_req_t *r, const char *b, ssize_t n)
{
    (void)r;
    snprintf(s_reply, sizeof(s_reply), "%.*s", (int)n, b);
    return ESP_OK;
}
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s) { return httpd_resp_send(r, s, (ssize_t)strlen(s)); }
esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t e, const char *m)
{
    (void)r;
    s_status = (int)e;
    snprintf(s_reply, sizeof(s_reply), "%s", m ? m : "");
    return ESP_OK;
}
esp_err_t system_mode_gate_http_send_refusal(httpd_req_t *req, const char *reason)
{
    f_mode_refusals++;
    s_status = 409;
    return httpd_resp_send(req, reason, (ssize_t)strlen(reason));
}

static const char *s_body;
static size_t s_off, s_chunk, s_fail_after;
static int s_fail_ret;
int httpd_req_recv(httpd_req_t *r, char *buf, size_t len)
{
    (void)r;
    size_t blen = s_body ? strlen(s_body) : 0;
    if (s_off >= s_fail_after) return s_fail_ret;
    if (s_off >= blen) return 0;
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
    s_body = body; s_off = 0; s_chunk = 3;
    s_fail_after = fail_after; s_fail_ret = fail_ret;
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
    char msg[192];
    memset(&f_facts, 0, sizeof(f_facts));
    f_facts.safety_link_up = true;
    f_facts.estop_verified = true;
    TEST_CHECK(readiness_gate_evaluate(&f_facts, msg, sizeof(msg)) == READINESS_GATE_OK, "setup: readiness gate passes");
    f_abort_calls = f_mode_refusals = 0;
    f_profile_running = f_autotune_running = false;
    f_all_calls = 0; f_all_long = false; f_all_t_test = -1.0f; f_all_result = true; f_all_err = "";
    memset(&f_status, 0, sizeof(f_status));
    f_run_item = NULL; f_item_on_refusal = NULL;
    f_danger = false;
}
#define NO_START() (f_all_calls == 0)

static void test_start_gates(void)
{
    TEST_SECTION("start: recovery / danger / readiness refusals: engine never invoked");
    reset();
    f_facts.recovery_mode = true;
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 409 && NO_START(), "recovery mode -> 409");
    TEST_CHECK(strstr(s_reply, "\"ok\":false") != NULL, "refusal is JSON");
    reset();
    f_facts.crash_have_record = true;
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 409 && NO_START(), "unacknowledged crash -> 409");
    TEST_CHECK(strstr(s_reply, "readiness_item") != NULL, "names readiness item");
    reset();
    f_facts.safety_link_up = true;
    f_facts.safety_trip_mask = 0x0020;
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 409 && NO_START(), "latched safety trip -> 409");
    reset();
    f_danger = true;
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 409 && NO_START(), "danger mode -> 409");
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all&t_test_c=900") == 409 && NO_START(),
               "danger mode also refuses a start with a test cone");
    f_danger = false;
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 200 && f_all_calls == 1, "control: starts when gates clear");
}

static void test_start_step(void)
{
    TEST_SECTION("start: body bounds; every one-zone request is refused with a plain text, no engine call");
    reset();
    TEST_CHECK(post(autotune_start_post_handler, "", 0, (size_t)-1, 0) == 400 && NO_START(), "empty body -> 400");
    {
        char big[194];
        memset(big, 'a', 193);
        big[193] = 0;
        memcpy(big, "scope=all&x=", 12);
        TEST_CHECK(post(autotune_start_post_handler, big, 193, (size_t)-1, 0) == 400 && NO_START(),
                   "193-byte body (delivered in full) -> 400, cap is 192");
    }
    TEST_CHECK(post(autotune_start_post_handler, "scope=all", -1, (size_t)-1, 0) == 400 && NO_START(), "content_len -1 -> 400");
    TEST_CHECK(post(autotune_start_post_handler, "scope=all", 20, (size_t)-1, 0) == 400 && NO_START(), "truncated -> 400");
    TEST_CHECK(post(autotune_start_post_handler, "scope=all", 9, 3, 0) == 400 && NO_START(), "peer closes mid-body -> 400");
    TEST_CHECK(post(autotune_start_post_handler, "scope=all", 9, 3, -1) == 400 && NO_START(), "recv error -> 400");
    /* The old one-zone bodies: step test, relay test, no scope at all, scope=zone, a bad scope. None reaches an engine; all say what to do. */
    const char *oldbody[] = { "zone=0", "zone=2&step_duty=0.25&rule=cohen-coon", "zone=1&method=relay&setpoint_c=500", "scope=zone&zone=1",
                              "scope=zone", "x=1", "zone=abc", "scope=banana&zone=0", "scope=&zone=0" };
    for (size_t i = 0; i < sizeof(oldbody) / sizeof(oldbody[0]); i++) {
        char m[120];
        reset();
        snprintf(m, sizeof(m), "body [%s] -> 400, no engine start", oldbody[i]);
        TEST_CHECK(post_ok(autotune_start_post_handler, oldbody[i]) == 400 && NO_START(), m);
    }
    reset();
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=zone&zone=1") == 400 && NO_START() &&
                   strstr(s_reply, "all-zones autotune") != NULL && strstr(s_reply, "no longer offered") != NULL,
               "scope=zone: a clear 400 that says to start the all-zones autotune");
    TEST_CHECK(post_ok(autotune_start_post_handler, "zone=0&method=relay&setpoint_c=500") == 400,
               "the relay start is not reachable either");
}

static void test_abort_accept(void)
{
    TEST_SECTION("abort / accept");
    reset();
    f_active = true;
    TEST_CHECK(post_ok(autotune_abort_post_handler, "") == 200 && f_abort_calls == 1, "(d) plain abort while running -> engine abort once");
    f_facts.recovery_mode = true;
    f_danger = true;
    TEST_CHECK(post_ok(autotune_abort_post_handler, "") == 200 && f_abort_calls == 2, "abort never gated");
    reset();
    f_dismiss_calls = 0; f_active = false;
    TEST_CHECK(post_ok(autotune_abort_post_handler, "") == 200 && f_dismiss_calls == 0 && f_abort_calls == 0 && strstr(s_reply, "no run active") != NULL,
               "(a) plain abort after DONE (no run) keeps the result and says no run active");
    TEST_CHECK(post_ok(autotune_abort_post_handler, "dismiss=1") == 200 && f_dismiss_calls == 1 && f_abort_calls == 0, "(b) dismiss=1 after DONE discards the result");
    f_has_result = true;
    TEST_CHECK(post_ok(autotune_abort_post_handler, "dismiss=1&nr=1") == 409 && f_dismiss_calls == 1 && strstr(s_reply, "nothing was cleared") != NULL, "(b2) dismiss=1&nr=1 while the board holds a result: 409, nothing discarded (stale page)");
    TEST_CHECK(post_ok(autotune_abort_post_handler, "dismiss=1") == 200 && f_dismiss_calls == 2, "(b3) the plain dismiss=1 (confirmed path) still discards");
    f_has_result = false;
    TEST_CHECK(post_ok(autotune_abort_post_handler, "dismiss=1&nr=1") == 200 && f_dismiss_calls == 3, "(b4) dismiss=1&nr=1 with no result on the board clears the message");
    f_not_ready = true; /* atcard L5: the stored result is not restored yet: neither form erases, 503 with a plain text */
    TEST_CHECK(post_ok(autotune_abort_post_handler, "dismiss=1&nr=1") == 503 && f_dismiss_calls == 3 && strstr(s_reply, "The board is still starting. Try again in a moment.") != NULL, "(b5) nr=1 before the boot restore: 503, nothing erased");
    TEST_CHECK(post_ok(autotune_abort_post_handler, "dismiss=1") == 503 && f_dismiss_calls == 3, "(b6) plain dismiss=1 before the boot restore: 503, nothing erased");
    f_not_ready = false;
    f_dismiss_calls = 1;
    f_active = true;
    TEST_CHECK(post_ok(autotune_abort_post_handler, "dismiss=1") == 409 && f_dismiss_calls == 1 && f_abort_calls == 0, "(c) dismiss=1 while a run is active: 409, no abort, nothing discarded");
    TEST_CHECK(post_ok(autotune_abort_post_handler, "dismiss=0") == 200 && f_dismiss_calls == 1, "dismiss=0 is not a dismiss");
    TEST_CHECK(post(autotune_abort_post_handler, "dismiss=1&xxxxxxxxxxxxxxxx", 27, (size_t)-1, 0) == 400, "an oversized abort body is refused");
    f_active = false;
    reset();
    /* OLDTUNE-D: no one-zone accept; with no all-zones result the accept answers 400, a body (the old ack_unsettled / adopt_ceiling fields) changes nothing. */
    TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 400, "accept without an all-zones result -> 400");
    TEST_CHECK(post_ok(autotune_accept_post_handler, "ack_unsettled=1&adopt_ceiling=1") == 400,
               "the removed one-zone body fields do not make an accept: still 400");
}

/* E6: scope=all start, the 409 mode gate (profile or autotune running), and the all-zones Accept stand-in. */
static void test_all_zones(void)
{
    TEST_SECTION("E6 start scope=all: mode gate 409, t_test_c, refusals; E5 all-zones accept");
    reset();
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 200 && f_all_calls == 1,
               "scope=all starts the all-zones run (no zone field needed), the single-zone engine is not touched");
    TEST_CHECK(f_all_t_test == 0.0f, "no t_test_c -> 0 (engine default)");
    TEST_CHECK(strstr(s_reply, "\"scope\":\"all\"") != NULL, "reply names the scope");
    TEST_CHECK(strstr(s_reply, "warning") == NULL && strcmp(s_reply, "{\"ok\":true,\"scope\":\"all\"}") == 0, "AT-FIT: no warning text from the engine: the reply is unchanged");
    f_all_warn = "predicted run time 14.2 h is 85% or more of the 16 h limit";
    reset();
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 200 && strcmp(s_reply, "{\"ok\":true,\"scope\":\"all\",\"warning\":\"predicted run time 14.2 h is 85% or more of the 16 h limit\"}") == 0,
               "AT-FIT: a started run with the engine's warning text answers ok with the warning field (the zones page shows it)");
    f_all_warn = "The stored model says zone 1 cannot reach 248F on the bring-up schedule (2 more zones); the tune measures the real kiln and replaces it. Predicted run time 14.2 h is 85% or more of the 16 h limit: a slow kiln may run out of time, and the relay or the result may then be flagged.";
    reset();
    {
        char want[600];
        snprintf(want, sizeof(want), "{\"ok\":true,\"scope\":\"all\",\"warning\":\"%s\"}", f_all_warn);
        TEST_CHECK(strlen(f_all_warn) > 193u && post_ok(autotune_start_post_handler, "scope=all") == 200 && strcmp(s_reply, want) == 0,
                   "AT-FIT: the joined model + run-time warning (over 250 chars) reaches the page complete, not clamped");
    }
    f_all_warn = "";
    reset();
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all&t_test_c=1000.5") == 200 && f_all_t_test == 1000.5f,
               "t_test_c is read in degrees C on the wire");
    {   /* E6b MED-1: the page used to send the unrounded float ("537.7777777777778", 17 characters); tt_val was 16 bytes and the read failed (400) */
        const int before = f_all_calls;
        TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all&t_test_c=537.7777777777778") == 200 && f_all_calls == before + 1 && f_all_t_test > 537.77f && f_all_t_test < 537.78f,
                   "a 17-character t_test_c is read, not refused");
        TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all&t_test_c=537.8") == 200 && f_all_t_test > 537.79f && f_all_t_test < 537.81f, "the page's one-decimal form is read");
        TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all&t_test_c=1234567890123456789012345") == 400, "a value longer than the buffer (25 characters) is still refused");
    }
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 200 && !f_all_long, "ATCANDLE1: no long_warmup field -> the settle-ended warm-up (default)");
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all&long_warmup=1") == 200 && f_all_long, "ATCANDLE1: long_warmup=1 -> the fixed 60 min warm-up");
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all&t_test_c=900.0&long_warmup=1") == 200 && f_all_long && f_all_t_test > 899.9f && f_all_t_test < 900.1f, "ATCANDLE1: long_warmup beside t_test_c");
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all&long_warmup=0") == 200 && !f_all_long, "ATCANDLE1: long_warmup=0 -> default");
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all&long_warmup=10") == 200 && !f_all_long, "ATCANDLE1: long_warmup=10 is not '1': the settle-ended warm-up (exactly \"1\" selects the long hold)");
    f_all_calls -= 5; /* the five ATCANDLE1 starts are not part of the call count the next check pins */
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all&t_test_c=abc") == 400 && f_all_calls == 3, "bad t_test_c -> 400, engine not called again");
    f_all_t_test = -1.0f;
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all&t_test_c=") == 200 && f_all_t_test == 0.0f, "empty t_test_c is the same as absent: default (0)");
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=banana&zone=0") == 400, "unknown scope -> 400");
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=zone&zone=1") == 400, "scope=zone is refused (no one-zone start)");
    reset();
    f_all_result = false;
    f_all_err = "zone 2: no thermocouple";
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 400 && strstr(s_reply, "zone 2: no thermocouple") != NULL,
               "engine refusal relayed as JSON 400");
    /* LOW-2: a refusal text at the engine's cap (319 chars) is cut to the reply buffers' size: the 400 and the 409 stay valid, complete JSON */
    {
        static char longerr[320];
        memset(longerr, 'a', sizeof(longerr) - 1u);
        longerr[sizeof(longerr) - 1u] = '\0';
        f_all_result = false;
        f_all_err = longerr;
        for (int pass = 0; pass < 2; pass++) {
            reset();
            f_all_result = false;
            f_all_err = longerr;
            if (pass == 0) for (size_t i = 20; i < 300; i += 40) longerr[i] = '"'; /* the 400 path escapes quotes (the 409 path prints the text as is: gate texts have none) */
            f_item_on_refusal = pass ? "tc_suspect" : NULL;
            const int st = post_ok(autotune_start_post_handler, "scope=all");
            const size_t rl = strlen(s_reply);
            int bs = 0;
            for (size_t i = 21; i + 2 < rl; i++) bs += (s_reply[i] == '\\');
            TEST_CHECK(st == (pass ? 409 : 400) && rl > 150u && rl < (pass ? 260u : 230u) && strncmp(s_reply, "{\"ok\":false", 11) == 0 && strcmp(s_reply + rl - 2u, "\"}") == 0 &&
                           s_reply[rl - 3u] != '\\' && (pass ? 1 : bs > 0),
                       pass ? "LOW-2: a 319-char refusal on the 409 path is cut, escaped and closed: complete JSON"
                            : "LOW-2: a 319-char refusal on the 400 path is cut, escaped and closed: complete JSON");
        }
        f_item_on_refusal = NULL;
        reset();
    }
    /* LOW-3: the scratch block cannot be allocated: 500, the engine is never called, no crash */
    reset();
    persist_scratch_test_fail_size = AZ_BODY_CAP + AZ_WARN_CAP + AZ_REPLY_CAP;
    persist_scratch_test_fail_nth = 1;
    persist_scratch_test_seen = 0;
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 500 && f_all_calls == 0, "LOW-3: scratch allocation failure -> 500, engine not called");
    persist_scratch_test_fail_nth = 0;
    reset();
    /* THE MODE GATE: a running profile or autotune refuses every start with 409 before the engine is reached. */
    reset();
    f_profile_running = true;
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 409 && NO_START(), "profile running: all-zones start -> 409, engine never invoked");
    TEST_CHECK(strstr(s_reply, "run_active") != NULL && strstr(s_reply, "profile") != NULL, "409 names the reason");
    TEST_CHECK(post_ok(autotune_start_post_handler, "zone=0") == 409 && NO_START(), "profile running: single-zone start -> 409 too");
    TEST_CHECK(post_ok(autotune_start_post_handler, "zone=0&method=relay&setpoint_c=500") == 409 && NO_START(), "profile running: relay start -> 409 too");
    reset();
    f_autotune_running = true;
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 409 && NO_START(), "autotune already running: start -> 409");
    TEST_CHECK(strstr(s_reply, "already running") != NULL, "409 says an autotune is running");
    f_autotune_running = false;
    TEST_CHECK(post_ok(autotune_start_post_handler, "scope=all") == 200 && f_all_calls == 1, "control: starts once nothing runs");
    /* Accept (E5): a finished all-zones result goes to the atomic all-zones accept; the single-zone accept is never reached. */
    reset();
    f_az_acc_calls = 0; f_az_acc_result = true; f_az_acc_status = AZ_ACC_OK; f_az_acc_gate = false;
    f_status.scope = AUTOTUNE_SCOPE_ALL;
    f_status.state = AUTOTUNE_ENGINE_DONE;
    TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 200 && f_az_acc_calls == 1 &&
                   strstr(s_reply, "\"zones_written\":2") != NULL,
               "all-zones result: accept -> 200 with the zone count, single-zone accept not called");
    f_az_acc_result = false; f_az_acc_gate = true;
    TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 409 && strstr(s_reply, "zone writes refused") != NULL,
               "mode gate / busy refusal -> 409 with the reason, nothing else called");
    f_az_acc_gate = false; f_az_acc_status = AZ_ACC_NOT_ACCEPTABLE; f_az_info.zone = 1;
    TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 400 && strstr(s_reply, "nothing was written") != NULL && strstr(s_reply, "zone 2 has no acceptable") != NULL,
               "a refused zone in the set -> 400 naming the zone, nothing written");
    f_az_acc_status = AZ_ACC_OUT_OF_BOUNDS; f_az_info.zone = 2; snprintf(f_az_info.what, sizeof(f_az_info.what), "Kp"); f_az_info.value = 1500.0f;
    TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 400 && strstr(s_reply, "zone 3: Kp = 1500") != NULL && strstr(s_reply, "nothing was written") != NULL,
               "MED1: an out-of-bound value -> 400 naming the zone, the quantity and the value");
    f_az_acc_status = AZ_ACC_OK; f_az_acc_result = true; f_az_acc_readback = true; f_az_acc_residual = true;
    TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 200 && strstr(s_reply, "saved (readback warning)") != NULL && strstr(s_reply, "\"coupling_note\":true") != NULL,
               "LOW3 / LOW7: a readback warning and the residual-coupling note are carried in the 200");
    f_az_acc_readback = f_az_acc_residual = false; f_az_acc_result = false;
    f_az_acc_gate = true;
    TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 409, "LOW5: the journal refusal rides the 409 path (the wrapper maps it with its reason)");
    f_az_acc_gate = false;
    f_az_acc_status = AZ_ACC_SAVE_FAILED;
    TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 500 && strstr(s_reply, "nothing was written") != NULL, "save failure -> 500, nothing written");
    f_az_acc_status = AZ_ACC_NOT_READY;
    TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 400 && strstr(s_reply, "no completed") != NULL, "no result (already accepted) -> 400");
    f_status.state = AUTOTUNE_ENGINE_ALLZONES;
    {   /* E6b LOW-6: an all-zones run in flight is a 409 of its own, never the single-zone accept's misleading 400 */
        const int acc_before = f_az_acc_calls;
        TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 409 && strstr(s_reply, "all-zones run in progress") != NULL && f_az_acc_calls == acc_before,
                   "all-zones run still in progress: 409 'all-zones run in progress', the all-zones accept not called");
    }
    /* E6b MED-3: a tuned zone was rewired since the run: 409 with its own text, nothing written */
    f_status.state = AUTOTUNE_ENGINE_DONE;
    f_az_acc_status = AZ_ACC_ZONES_CHANGED;
    TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 409 && strstr(s_reply, "zones changed since the run") != NULL && strstr(s_reply, "nothing was written") != NULL,
               "rewired zone after the run: 409 'zones changed since the run'");
    /* E6b LOW-4: every blocking flag set: all 13 names are in the 409, none cut off */
    f_az_acc_status = AZ_ACC_NOT_ACCEPTABLE; f_az_info.zone = 0xFFu; f_az_blocked = AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS;
    TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 409, "all blocking flags: 409");
    {
        int named = 0, expect = 0;
        for (size_t i = 0; i < sizeof(k_az_flag_names) / sizeof(k_az_flag_names[0]); i++) {
            if (!(AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS & k_az_flag_names[i].mask)) continue;
            expect++;
            if (strstr(s_reply, k_az_flag_names[i].name) != NULL) named++;
        }
        TEST_CHECK(expect == 13 && named == 13, "LOW-4: all 13 blocking flag names are in the 409 text (the old 88-byte list cut them off)");
        TEST_CHECK(strstr(s_reply, "not accepted, nothing written") != NULL && s_reply[strlen(s_reply) - 1] == '}', "LOW-4: the text still ends properly and the JSON is closed");
    }
    f_az_blocked = 0u; f_az_info.zone = 0;
    reset();
    f_status.scope = AUTOTUNE_SCOPE_ZONE;
    TEST_CHECK(post(autotune_accept_post_handler, "", 0, (size_t)-1, 0) == 400, "OLDTUNE-D: a status that is not an all-zones scope has nothing to accept: 400");
}

int main(void)
{
    test_all_zones();
    test_start_gates();
    test_start_step();
    test_abort_accept();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
