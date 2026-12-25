// Host test for GET /api/run_energy (ROADMAP row COST, package e2): http/run_energy_http.c over the REAL persist/run_energy.c
// (linked, driven with run_energy_tick). Faked: the httpd transport and the route registrar.
//
// Pins: the route is registered and OPEN in the real tier table; states none / running / ended; ended_ago_s (the field e2 added to
// run_energy); every flag; bucket count 0, 1, 192; the worst-case body length against RUN_ENERGY_HTTP_JSON_MAX and the formatter
// refusing (returning 0, never truncating) when the buffer is one byte short; an allocation failure answers 500.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_test_failures = 0;
int g_test_count = 0;

#include "test_common.h"

#define KILNCTL_PERSIST_SCRATCH_TEST_HOOK 1
#define __attribute__(x)
#include "../drivers/http/run_energy_http.c"
#undef __attribute__
#include "../drivers/http/route_tier_table.h"

size_t persist_scratch_test_fail_size;
int persist_scratch_test_fail_nth;
int persist_scratch_test_seen;
httpd_handle_t wifi_provision_http_get_server(void) { return (httpd_handle_t)0x1; }

static char s_uri[48];
static int s_method;
static esp_err_t (*h_get)(httpd_req_t *);
esp_err_t kiln_http_register(httpd_handle_t server, const httpd_uri_t *u)
{
    (void)server;
    snprintf(s_uri, sizeof(s_uri), "%s", u->uri);
    s_method = (int)u->method;
    h_get = u->handler;
    return ESP_OK;
}

static int s_status;
static char s_reply[RUN_ENERGY_HTTP_JSON_MAX + 64];
static size_t s_reply_len;
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { (void)r; (void)t; return ESP_OK; }
esp_err_t httpd_resp_send(httpd_req_t *r, const char *b, ssize_t n)
{
    (void)r;
    s_reply_len = (size_t)n;
    snprintf(s_reply, sizeof(s_reply), "%.*s", (int)n, b);
    return ESP_OK;
}
esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t e, const char *m)
{
    (void)r;
    s_status = (int)e;
    snprintf(s_reply, sizeof(s_reply), "%s", m ? m : "");
    return ESP_OK;
}

static void get(void)
{
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    s_status = 200;
    s_reply[0] = '\0';
    s_reply_len = 0;
    TEST_CHECK(h_get(&req) == ESP_OK, "handler returns ESP_OK");
}
static bool has(const char *t) { return strstr(s_reply, t) != NULL; }

static uint32_t s_now = 1000000u;
static float s_on[1] = {1.0f};
static float s_plate[1] = {3600.0f};
static void tick(bool active, uint64_t key)
{
    s_now += 1000u;
    run_energy_in_t in;
    memset(&in, 0, sizeof(in));
    in.run_active = active;
    in.run_key = key;
    in.now_ms = s_now;
    in.zone_count = 1;
    in.zone_on = s_on;
    in.zone_nameplate_w = s_plate;
    in.nameplate_total_w = 3600.0f;
    run_energy_tick(&in);
}
static void run_secs(bool active, uint64_t key, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) tick(active, key);
}

static void test_route(void)
{
    TEST_SECTION("route registration and tier");
    TEST_CHECK(run_energy_http_start() == ESP_OK, "start registers");
    TEST_CHECK(strcmp(s_uri, "/api/run_energy") == 0 && s_method == HTTP_GET && h_get != NULL, "GET /api/run_energy");
    route_tier_t found = ROUTE_TIER_ADMIN;
    bool have = false;
    int rows = 0;
    for (size_t k = 0; k < sizeof(kRouteTierTable) / sizeof(kRouteTierTable[0]); k++) {
        if (strcmp(kRouteTierTable[k].uri, "/api/run_energy") == 0) {
            rows++;
            if ((int)kRouteTierTable[k].method == HTTP_GET) { found = kRouteTierTable[k].tier; have = true; }
        }
    }
    TEST_CHECK(have && found == ROUTE_TIER_OPEN && rows == 1, "OPEN, and no other method has a row");
}

static void test_states(void)
{
    TEST_SECTION("none / running / ended");
    run_energy_init();
    get();
    TEST_CHECK(s_status == 200 && has("\"state\":\"none\"") && has("\"buckets\":[]") && has("\"total_wh\":0,") && has("\"v\":1,"),
               "no run since boot: state none, empty buckets");
    run_secs(true, 7, 1);
    get();
    TEST_CHECK(has("\"state\":\"running\"") && has("\"elapsed_s\":0,") && has("\"ended_ago_s\":0,") && has("\"buckets\":[]"),
               "first tick of a run: running, bucket count 0");
    run_secs(true, 7, 600);
    get();
    TEST_CHECK(has("\"state\":\"running\"") && has("\"elapsed_s\":600,") && has("\"bucket_s\":900,") && has("\"source\":\"estimated\""),
               "running: 600 s elapsed, estimated source");
    TEST_CHECK(has("\"buckets\":[600]") && has("\"total_wh\":600,"), "one bucket in use: 3600 W for 600 s = 600 Wh");
    run_secs(false, 7, 1);
    get();
    TEST_CHECK(has("\"state\":\"ended\"") && has("\"ended_ago_s\":0,") && has("\"elapsed_s\":600,"), "run ended this tick: ended_ago 0");
    run_secs(false, 7, 125);
    get();
    TEST_CHECK(has("\"state\":\"ended\"") && has("\"ended_ago_s\":125,") && has("\"elapsed_s\":600,") && has("\"buckets\":[600]"),
               "125 s after the end: ended_ago_s 125, run totals frozen");
    run_secs(true, 8, 3);
    get();
    TEST_CHECK(has("\"state\":\"running\"") && has("\"ended_ago_s\":0,"), "a new run: running again, ended_ago back to 0");
}

static void test_bucket_counts(void)
{
    TEST_SECTION("bucket count 0, 1, 2, 192");
    run_energy_init();
    run_secs(true, 1, 1);
    get();
    TEST_CHECK(has("\"buckets\":[]"), "0 buckets at elapsed 0");
    run_secs(true, 1, 1);
    get();
    TEST_CHECK(has("\"buckets\":[1]"), "1 bucket at elapsed 1 s");
    run_secs(true, 1, 899);
    get();
    TEST_CHECK(has("\"elapsed_s\":900,") && has("\"buckets\":[900]"), "exactly 900 s: still 1 bucket");
    run_secs(true, 1, 1);
    get();
    TEST_CHECK(has("\"buckets\":[900,1]"), "901 s: 2 buckets");
    run_energy_init();
    run_secs(true, 2, 192u * 900u + 5000u);
    get();
    const char *p = strstr(s_reply, "\"buckets\":[");
    int commas = 0;
    for (const char *q = p; q && *q && *q != ']'; q++) commas += (*q == ',');
    TEST_CHECK(p != NULL && commas == 191, "192 buckets at 48 h and beyond (191 separators)");
    TEST_CHECK(has("\"overflow_48h\":true") && has("\"overflow_wh\":"), "energy past 48 h is flagged, not in a bucket");
}

static void fill_worst(run_energy_snapshot_t *s)
{
    memset(s, 0, sizeof(*s));
    s->valid = 1;
    s->active = 0;
    s->flags = 0xFFFFu;
    s->elapsed_s = 4294967295u;
    s->ended_ago_s = 4294967295u;
    s->total_wh = 4294967295u;
    s->overflow_wh = 4294967295u;
    s->measured_s = 4294967295u;
    s->estimated_s = 4294967294u;
    for (unsigned i = 0; i < RUN_ENERGY_BUCKETS; i++) s->buckets[i] = 65535u;
}

static void test_worst_case_and_flags(void)
{
    TEST_SECTION("worst-case length, no truncation, flags");
    static run_energy_snapshot_t s;
    static char buf[RUN_ENERGY_HTTP_JSON_MAX];
    fill_worst(&s);
    size_t n = run_energy_http_format(&s, buf, sizeof(buf));
    printf("   worst-case body: %u bytes (buffer %u)\n", (unsigned)n, (unsigned)RUN_ENERGY_HTTP_JSON_MAX);
    TEST_CHECK(n > 0 && n == strlen(buf), "worst case formats");
    TEST_CHECK(n == 1560u, "the worst-case length is pinned at 1560 bytes");
    TEST_CHECK(n + 1u <= RUN_ENERGY_HTTP_JSON_MAX, "worst case fits the buffer with its NUL");
    TEST_CHECK(run_energy_http_format(&s, buf, n + 1u) == n, "exact fit (length + NUL) works");
    TEST_CHECK(run_energy_http_format(&s, buf, n) == 0u, "one byte short is an error, never a truncated body");
    TEST_CHECK(run_energy_http_format(&s, buf, 20u) == 0u, "a tiny buffer is an error");
    fill_worst(&s);
    n = run_energy_http_format(&s, buf, sizeof(buf));
    TEST_CHECK(strstr(buf, "\"flags\":65535,\"measured_low\":true,\"measured_high\":true,\"measured_below_nameplate\":true,\"measured_untrusted\":true,\"nameplate_missing\":true,"
                           "\"rebased\":true,\"overflow_48h\":true,\"bucket_saturated\":true,") != NULL,
               "every flag true when all bits set");
    TEST_CHECK(strstr(buf, "\"source\":\"mixed\"") != NULL, "measured_low set: mixed, never measured");
    s.flags = RUN_ENERGY_FLAG_MEASURED_LOW;
    n = run_energy_http_format(&s, buf, sizeof(buf));
    TEST_CHECK(n > 0 && strstr(buf, "\"flags\":16,\"measured_low\":true,\"measured_high\":false,\"measured_below_nameplate\":false,\"measured_untrusted\":false,\"nameplate_missing\":false,") != NULL,
               "only measured_low");
    s.flags = RUN_ENERGY_FLAG_NAMEPLATE_MISSING;
    n = run_energy_http_format(&s, buf, sizeof(buf));
    TEST_CHECK(n > 0 && strstr(buf, "\"flags\":1,\"measured_low\":false,\"measured_high\":false,\"measured_below_nameplate\":false,\"measured_untrusted\":false,\"nameplate_missing\":true,") != NULL,
               "only nameplate_missing");
    s.measured_s = 0;
    s.estimated_s = 10;
    s.active = 1;
    n = run_energy_http_format(&s, buf, sizeof(buf));
    TEST_CHECK(n > 0 && strstr(buf, "\"source\":\"estimated\"") != NULL, "no measured seconds: estimated");
    TEST_CHECK(n > 0 && strstr(buf, "\"ended_ago_s\":0,") != NULL, "running reports ended_ago 0");
    /* A run past 48 h whose last buckets are all zero still reports exactly 192 buckets (the cap comes from the elapsed time). */
    memset(s.buckets, 0, sizeof(s.buckets));
    s.elapsed_s = 4294967295u;
    n = run_energy_http_format(&s, buf, sizeof(buf));
    int cm = 0;
    for (const char *q = strstr(buf, "\"buckets\":["); q && *q && *q != ']'; q++) cm += (*q == ',');
    TEST_CHECK(n > 0 && cm == 191, "192 zero buckets at 48 h and beyond: 191 separators");
    s.elapsed_s = 900u * 191u + 1u; /* inside the 192nd bucket */
    n = run_energy_http_format(&s, buf, sizeof(buf));
    cm = 0;
    for (const char *q = strstr(buf, "\"buckets\":["); q && *q && *q != ']'; q++) cm += (*q == ',');
    TEST_CHECK(n > 0 && cm == 191, "elapsed inside the 192nd bucket: 192 buckets");
    s.elapsed_s = 900u * 191u;
    n = run_energy_http_format(&s, buf, sizeof(buf));
    cm = 0;
    for (const char *q = strstr(buf, "\"buckets\":["); q && *q && *q != ']'; q++) cm += (*q == ',');
    TEST_CHECK(n > 0 && cm == 190, "elapsed ends exactly at bucket 191: 191 buckets");
    TEST_CHECK(run_energy_http_format(NULL, buf, sizeof(buf)) == 0u && run_energy_http_format(&s, NULL, 10u) == 0u, "NULL arguments are refused");
}

static const char *src_of(uint32_t meas, uint32_t est, uint16_t flags, bool valid)
{
    static run_energy_snapshot_t t;
    static char b[RUN_ENERGY_HTTP_JSON_MAX];
    memset(&t, 0, sizeof(t));
    t.valid = valid ? 1 : 0;
    t.measured_s = meas;
    t.estimated_s = est;
    t.flags = flags;
    if (run_energy_http_format(&t, b, sizeof(b)) == 0u) return "ERR";
    static char out[16];
    const char *p = strstr(b, "\"source\":\"");
    if (!p) return "NOSRC";
    p += 10;
    size_t k = 0;
    while (*p && *p != '"' && k < sizeof(out) - 1) out[k++] = *p++;
    out[k] = '\0';
    return out;
}

static void test_source_rule(void)
{
    TEST_SECTION("source: none / estimated / measured / mixed, every boundary");
    TEST_CHECK(strcmp(src_of(0, 0, 0, false), "none") == 0, "no run: none");
    TEST_CHECK(strcmp(src_of(0, 0, 0, true), "estimated") == 0, "0/0 seconds: estimated");
    TEST_CHECK(strcmp(src_of(0, 100, 0, true), "estimated") == 0, "no measured seconds: estimated");
    TEST_CHECK(strcmp(src_of(100, 0, 0, true), "measured") == 0, "all measured: measured");
    TEST_CHECK(strcmp(src_of(95, 5, 0, true), "measured") == 0, "exactly 5 percent estimated: measured");
    TEST_CHECK(strcmp(src_of(94, 6, 0, true), "mixed") == 0, "6 percent estimated: mixed");
    TEST_CHECK(strcmp(src_of(949, 51, 0, true), "mixed") == 0, "just above 5 percent (5.1): mixed");
    TEST_CHECK(strcmp(src_of(951, 49, 0, true), "measured") == 0, "just below 5 percent (4.9): measured");
    TEST_CHECK(strcmp(src_of(100, 0, RUN_ENERGY_FLAG_MEASURED_LOW, true), "mixed") == 0, "measured_low set: mixed even with no estimated seconds");
    TEST_CHECK(strcmp(src_of(50, 50, 0, true), "mixed") == 0, "equal counts: mixed");
    TEST_CHECK(strcmp(src_of(1, 99, 0, true), "mixed") == 0, "mostly estimated but some measured: mixed");
    TEST_CHECK(strcmp(src_of(4294967295u, 4294967295u, 0, true), "mixed") == 0, "no 32 bit overflow in the share");
}

static int commas_in_buckets(const char *b)
{
    int c = 0;
    const char *q = strstr(b, "\"buckets\":[");
    for (; q && *q && *q != ']'; q++) c += (*q == ',');
    return c;
}

static void test_last_nonzero_bucket(void)
{
    TEST_SECTION("buckets in use never fewer than the last non-zero one");
    static run_energy_snapshot_t t;
    static char b[RUN_ENERGY_HTTP_JSON_MAX];
    memset(&t, 0, sizeof(t));
    t.valid = 1;
    t.elapsed_s = 900u; /* 1003 ms ticks: elapsed reads 900 while a second of energy landed in bucket 1 */
    t.buckets[0] = 900u;
    t.buckets[1] = 1u;
    TEST_CHECK(run_energy_http_format(&t, b, sizeof(b)) > 0u && strstr(b, "\"buckets\":[900,1]") != NULL, "elapsed 900 with bucket 1 non-zero: [900,1]");
    memset(&t, 0, sizeof(t));
    t.valid = 1;
    t.elapsed_s = 0u; /* a first-tick measured delta lands in bucket 0 */
    t.buckets[0] = 5u;
    TEST_CHECK(run_energy_http_format(&t, b, sizeof(b)) > 0u && strstr(b, "\"buckets\":[5]") != NULL, "elapsed 0 with bucket 0 non-zero: [5]");
    t.buckets[0] = 0u;
    t.buckets[3] = 7u;
    TEST_CHECK(run_energy_http_format(&t, b, sizeof(b)) > 0u && strstr(b, "\"buckets\":[0,0,0,7]") != NULL && commas_in_buckets(b) == 3, "a later non-zero bucket extends the array");
}

static void test_alloc_failure(void)
{
    TEST_SECTION("allocation failure answers 500");
    persist_scratch_test_fail_size = sizeof(re_http_scratch_t);
    persist_scratch_test_fail_nth = 1;
    persist_scratch_test_seen = 0;
    get();
    persist_scratch_test_fail_nth = 0;
    TEST_CHECK(s_status == 500 && has("out of memory"), "scratch OOM -> 500, no crash");
    get();
    TEST_CHECK(s_status == 200 && has("\"v\":1,"), "and the next request works");
}

int main(void)
{
    run_energy_init();
    test_route();
    test_states();
    test_bucket_counts();
    test_worst_case_and_flags();
    test_source_rule();
    test_last_nonzero_bucket();
    test_alloc_failure();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
