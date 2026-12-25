// Host test for GET/POST /api/rates (ROADMAP row COST, package r1): http/energy_rates_http.c over the REAL store
// (persist/energy_rates_cfg.c over a real cfg_fs scratch dir) and the REAL pure module (persist/energy_rates.c).
// Faked: the httpd transport, the route registrar, the restore fence and the restore 409 sender.
//
// Pins: the route tiers (GET OPEN, POST ADMIN, read from the real route_tier_table.h); GET serves the schedule and
// the body is valid JSON that fits its buffer; POST saves a valid table; each invalid field is refused with a
// message naming it and nothing is saved (store untouched, no flash write); an oversized, empty or truncated body
// is refused; an unmounted cfg is a 503; a restore in flight is a 409; a failed write is not a success; escapes.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define TRH_MKDIR(p) _mkdir(p)
#define TRH_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define TRH_MKDIR(p) mkdir((p), 0755)
#define TRH_RMDIR(p) rmdir(p)
#endif

int g_test_failures = 0;
int g_test_count = 0;

#include "test_common.h"

#include "esp_err.h"
#include "esp_http_server.h"
#include "fake_kv.h"
#include "cfg_fs.h"
#include "backup_json.h"
#include "system_mode_gate.h"

#define TAG TAG_er_cfg
#include "../drivers/persist/energy_rates.c"
#include "../drivers/persist/energy_rates_cfg.c"
#undef TAG
#include "../drivers/http/energy_rates_http.c"
#include "../drivers/http/route_tier_table.h"

/* ---- fakes ---- */
bool relay_authority_reset_in_flight(void) { return false; }
bool relay_authority_reset_refuses_writer(void) { return false; }
httpd_handle_t wifi_provision_http_get_server(void) { return (httpd_handle_t)0x1; }

typedef struct {
    char uri[48];
    int method;
    esp_err_t (*handler)(httpd_req_t *);
} reg_t;
static reg_t s_reg[8];
static int s_reg_n;
esp_err_t kiln_http_register(httpd_handle_t server, const httpd_uri_t *u)
{
    (void)server;
    snprintf(s_reg[s_reg_n].uri, sizeof(s_reg[s_reg_n].uri), "%s", u->uri);
    s_reg[s_reg_n].method = (int)u->method;
    s_reg[s_reg_n].handler = u->handler;
    s_reg_n++;
    return ESP_OK;
}

/* A firing is running: the real mode gate would refuse every write. Pricing is not a control write (owner: edits are
 * ADMIN-tier only), so the handler must never ask the gate. A mode gate added to POST /api/rates fails the test. */
static bool s_firing_running;
static int s_gate_calls;
bool system_mode_gate_check(sys_action_t action, const sys_mode_snapshot_t *snap, char *reason, size_t reason_cap)
{
    (void)action;
    (void)snap;
    s_gate_calls++;
    if (reason && reason_cap) {
        snprintf(reason, reason_cap, "a firing is running");
    }
    return s_firing_running;
}

static bool s_restore_in_flight;
static int s_refusals;
bool backup_import_restore_in_flight(void) { return s_restore_in_flight; }

static int s_status;
static char s_reply[4096];
static int s_sent_n;
esp_err_t system_mode_gate_http_send_refusal(httpd_req_t *req, const char *reason)
{
    (void)req;
    snprintf(s_reply, sizeof(s_reply), "%s", reason ? reason : "");
    s_refusals++;
    s_status = 409;
    return ESP_OK;
}
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { (void)r; (void)t; return ESP_OK; }
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) { (void)r; s_status = atoi(s); return ESP_OK; }
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s)
{
    (void)r;
    snprintf(s_reply, sizeof(s_reply), "%s", s ? s : "");
    s_sent_n++;
    return ESP_OK;
}
esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, long long len)
{
    (void)r;
    if (len < 0 || len >= (long long)sizeof(s_reply)) {
        return ESP_FAIL;
    }
    memcpy(s_reply, buf, (size_t)len);
    s_reply[len] = '\0';
    s_sent_n++;
    return ESP_OK;
}
esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t e, const char *m)
{
    (void)r;
    s_status = (int)e;
    snprintf(s_reply, sizeof(s_reply), "%s", m ? m : "");
    s_sent_n++;
    return ESP_OK;
}

static const char *s_body;
static size_t s_body_len, s_off, s_fail_after;
static int s_recv_calls;
int httpd_req_recv(httpd_req_t *r, char *buf, size_t buf_len)
{
    (void)r;
    s_recv_calls++;
    if (s_off >= s_fail_after || !s_body || s_off >= s_body_len) {
        return 0;
    }
    size_t rem = s_body_len - s_off;
    size_t n = rem < buf_len ? rem : buf_len;
    if (n > 7) {
        n = 7; /* force the body loop to iterate */
    }
    memcpy(buf, s_body + s_off, n);
    s_off += n;
    return (int)n;
}

static esp_err_t (*h_get)(httpd_req_t *);
static esp_err_t (*h_post)(httpd_req_t *);

#define TRH_BASE "cfg_fs_test_energy_rates_http"
static int s_writes;
static bool s_fail_writes;
static esp_err_t trh_write(const char *rel_path, const void *data, size_t len)
{
    s_writes++;
    if (s_fail_writes) return ESP_FAIL;
    return cfg_fs_write_atomic(rel_path, data, len);
}

static void trh_clean(void)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/.tmp/%s", TRH_BASE, ENERGY_RATES_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/%s", TRH_BASE, ENERGY_RATES_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/%s.bad", TRH_BASE, ENERGY_RATES_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/.tmp", TRH_BASE);
    TRH_RMDIR(path);
    TRH_RMDIR(TRH_BASE);
}

static void fresh(void)
{
    cfg_fs_deinit();
    trh_clean();
    TRH_MKDIR(TRH_BASE);
    pref_cfg_fs_reset_write_fn_for_test();
    TEST_CHECK(cfg_fs_init(TRH_BASE, NULL) == ESP_OK, "setup: the scratch cfg mounts");
    energy_rates_cfg_reset_for_test();
    (void)energy_rates_cfg_start();
    s_writes = 0;
    s_fail_writes = false;
    s_restore_in_flight = false;
    s_refusals = 0;
    pref_cfg_fs_set_write_fn(trh_write);
}

static int post(const char *body, long long declared_len)
{
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = declared_len >= 0 ? (size_t)declared_len : (body ? strlen(body) : 0);
    s_body = body;
    s_body_len = body ? strlen(body) : 0;
    s_off = 0;
    s_fail_after = (size_t)-1;
    s_recv_calls = 0;
    s_status = 200;
    s_reply[0] = '\0';
    TEST_CHECK(h_post(&req) == ESP_OK, "POST handler returns ESP_OK");
    return s_status;
}

static int get(void)
{
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    s_status = 200;
    s_reply[0] = '\0';
    TEST_CHECK(h_get(&req) == ESP_OK, "GET handler returns ESP_OK");
    return s_status;
}

static void expect_json_valid(const char *what)
{
    char jerr[80];
    TEST_CHECK(backup_json_validate_document(s_reply, jerr, sizeof(jerr)), what);
}

static const char *kGood =
    "currency=%24&note=SDG%26E+TOU&default_price=4372&n=2&e0=4095%2C127%2C960%2C1260%2C6150&e1=4095%2C127%2C0%2C960%2C3000";

static void test_registration_and_tiers(void)
{
    TEST_SECTION("route registration + auth tiers (GET OPEN, POST ADMIN)");
    s_reg_n = 0;
    TEST_CHECK(energy_rates_http_start() == ESP_OK, "energy_rates_http_start registers");
    TEST_CHECK(s_reg_n == 2, "two routes registered");
    int seen_get = 0, seen_post = 0;
    for (int i = 0; i < s_reg_n; i++) {
        route_tier_t found = ROUTE_TIER_SAFETY_REDUCE;
        bool have = false;
        for (size_t k = 0; k < sizeof(kRouteTierTable) / sizeof(kRouteTierTable[0]); k++) {
            if (strcmp(kRouteTierTable[k].uri, s_reg[i].uri) == 0 && (int)kRouteTierTable[k].method == s_reg[i].method) {
                found = kRouteTierTable[k].tier;
                have = true;
            }
        }
        TEST_CHECK(strcmp(s_reg[i].uri, "/api/rates") == 0 && have, "route is /api/rates and has a tier row");
        if (s_reg[i].method == HTTP_GET) {
            h_get = s_reg[i].handler;
            seen_get++;
            TEST_CHECK(have && found == ROUTE_TIER_OPEN, "GET /api/rates is OPEN (logged-out viewers see the schedule)");
        } else if (s_reg[i].method == HTTP_POST) {
            h_post = s_reg[i].handler;
            seen_post++;
            TEST_CHECK(have && found == ROUTE_TIER_ADMIN, "POST /api/rates is ADMIN (a logged-out POST is refused by the tier)");
        }
    }
    TEST_CHECK(seen_get == 1 && seen_post == 1 && h_get && h_post, "one GET and one POST handler");
}

static void test_get_default_and_saved(void)
{
    TEST_SECTION("GET serves the factory schedule, then the saved one");
    fresh();
    TEST_CHECK(get() == 200, "GET answers 200 with no credentials in the handler (the tier is the gate)");
    expect_json_valid("factory schedule JSON is valid");
    TEST_CHECK(strstr(s_reply, "\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[]") != NULL &&
                   strstr(s_reply, "\"max_entries\":24,\"price_unit\":0.0001}") != NULL,
               "factory body: empty schedule, documented shape");
    TEST_CHECK(post(kGood, -1) == 200 && strstr(s_reply, "\"ok\":true") != NULL, "a valid table saves");
    TEST_CHECK(s_writes == 1, "with exactly one flash write");
    TEST_CHECK(get() == 200, "GET after save");
    expect_json_valid("saved schedule JSON is valid");
    TEST_CHECK(strstr(s_reply, "\"note\":\"SDG\\u0026E TOU\",\"default_price\":4372,\"entries\":[{\"months\":4095,\"days\":127,\"start_min\":960,\"end_min\":1260,\"price\":6150},"
                               "{\"months\":4095,\"days\":127,\"start_min\":0,\"end_min\":960,\"price\":3000}]") != NULL,
               "GET returns what was saved, in order");
    energy_rates_cfg_reset_for_test();
    (void)energy_rates_cfg_start();
    TEST_CHECK(get() == 200 && strstr(s_reply, "\"default_price\":4372") != NULL, "the saved schedule survives a reboot");
}

static void test_post_invalid_refused_nothing_saved(void)
{
    TEST_SECTION("POST refuses each invalid field with a message naming it; nothing is saved");
    static const struct { const char *body; const char *names; } bad[] = {
        { "note=&default_price=0&n=0", "currency" },
        { "currency=%24&default_price=0&n=0", "note" },
        { "currency=%24&note=&n=0", "default_price" },
        { "currency=%24&note=&default_price=0", "n " },
        { "currency=%24&note=&default_price=60001&n=0", "default_price" },
        { "currency=ABCD&note=&default_price=0&n=0", "currency" },
        { "currency=%01&note=&default_price=0&n=0", "currency" },
        { "currency=%24&note=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa&default_price=0&n=0", "note" },
        { "currency=%24&note=&default_price=0&n=25", "at most 24" },
        { "currency=%24&note=&default_price=0&n=1", "entries[0]" },
        { "currency=%24&note=&default_price=0&n=1&e0=0,1,0,10,5", "entries[0].months" },
        { "currency=%24&note=&default_price=0&n=1&e0=1,0,0,10,5", "entries[0].days" },
        { "currency=%24&note=&default_price=0&n=1&e0=1,1,1440,1440,5", "entries[0].start_min" },
        { "currency=%24&note=&default_price=0&n=2&e0=1,1,0,10,5&e1=1,1,10,10,5", "entries[1].end_min" },
        { "currency=%24&note=&default_price=0&n=1&e0=1,1,0,10,60001", "entries[0].price" },
        { "currency=%24&note=&default_price=0&n=1&e0=1,1,0,10,0", "entries[0].price" },
        { "", "body missing" },
    };
    fresh();
    TEST_CHECK(post(kGood, -1) == 200, "seed a valid schedule");
    int w = s_writes;
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        int st = post(bad[i].body, bad[i].body[0] ? -1 : 0);
        TEST_CHECK(st == 400 && strstr(s_reply, bad[i].names) != NULL, bad[i].names);
        TEST_CHECK(s_writes == w, "no flash write for a refused POST");
    }
    TEST_CHECK(get() == 200 && strstr(s_reply, "\"default_price\":4372") != NULL && strstr(s_reply, "\"price\":6150") != NULL,
               "the stored schedule is untouched by every refusal");
}

static void test_body_limits_and_transport(void)
{
    TEST_SECTION("body limits: too large, exactly at the limit, truncated, unmounted, restore in flight, failed write");
    fresh();
    TEST_CHECK(post(kGood, ENERGY_RATES_BODY_MAX + 1) == 400 && s_recv_calls == 0 && s_writes == 0,
               "Content-Length 2049: 400 before any byte is read, nothing saved");
    TEST_CHECK(strstr(s_reply, "2048") != NULL, "and the message states the limit");
    TEST_CHECK(post(kGood, 0) == 400, "Content-Length 0: 400");
    static char big[ENERGY_RATES_BODY_MAX + 8];
    size_t o = (size_t)snprintf(big, sizeof(big), "%s&pad=", kGood);
    memset(big + o, 'x', ENERGY_RATES_BODY_MAX - o);
    big[ENERGY_RATES_BODY_MAX] = '\0';
    TEST_CHECK(strlen(big) == ENERGY_RATES_BODY_MAX && post(big, -1) == 200 && s_writes == 1,
               "a valid body of exactly 2048 bytes is accepted (extra fields ignored)");
    fresh();
    /* truncated: Content-Length promises more than arrives */
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = strlen(kGood);
    s_body = kGood;
    s_body_len = strlen(kGood);
    s_off = 0;
    s_fail_after = 20;
    s_status = 200;
    TEST_CHECK(h_post(&req) == ESP_OK && s_status == 400 && s_writes == 0, "a body cut short is refused, nothing saved");

    TEST_CHECK(post(kGood, -1) == 200, "seed");
    cfg_fs_deinit();
    s_writes = 0;
    int st = post("currency=%24&note=&default_price=5&n=0", -1);
    TEST_CHECK(st == 503 && s_recv_calls == 0 && s_writes == 0, "an unmounted cfg is a 503 before the body is read");
    fresh();
    TEST_CHECK(post(kGood, -1) == 200, "seed");
    s_restore_in_flight = true;
    TEST_CHECK(post("currency=%24&note=&default_price=5&n=0", -1) == 409 && s_refusals == 1 && s_recv_calls == 0,
               "a restore in flight is a 409");
    TEST_CHECK(strcmp(s_reply, "A backup restore is in progress. Try again when it has finished.") == 0,
               "the restore 409 has its own plain text");
    s_restore_in_flight = false;
    s_fail_writes = true;
    st = post("currency=%24&note=&default_price=5&n=0", -1);
    TEST_CHECK(st != 200 && strstr(s_reply, "\"ok\":true") == NULL, "a failed write is never reported as success");
    s_fail_writes = false;
    TEST_CHECK(get() == 200 && strstr(s_reply, "\"default_price\":4372") != NULL,
               "and the live schedule is the previous one");
    TEST_CHECK(post("currency=%24&note=&default_price=5&n=0", -1) == 200, "the next valid POST works");
}

static void test_post_accepted_while_firing(void)
{
    TEST_SECTION("POST /api/rates is accepted while a firing is running (no mode gate); duplicate key and e<i> past n");
    fresh();
    s_firing_running = true;
    s_gate_calls = 0;
    TEST_CHECK(post(kGood, -1) == 200 && strstr(s_reply, "\"ok\":true") != NULL, "a valid POST saves during a firing");
    TEST_CHECK(s_gate_calls == 0, "and never consults the mode gate");
    TEST_CHECK(get() == 200 && strstr(s_reply, "\"default_price\":4372") != NULL, "the schedule is live");
    s_firing_running = false;
    /* duplicate form keys: the first wins */
    TEST_CHECK(post("currency=%24&currency=%E2%82%AC&note=&default_price=7&default_price=9&n=0", -1) == 200 &&
                   get() == 200 && strstr(s_reply, "\"default_price\":7") != NULL &&
                   strstr(s_reply, "\"currency\":\"$\"") != NULL,
               "duplicate keys: the first value wins");
    /* e<i> fields beyond n are ignored, even when invalid */
    TEST_CHECK(post("currency=%24&note=&default_price=3&n=1&e0=1,1,0,10,5&e1=garbage&e5=nonsense", -1) == 200 &&
                   get() == 200 && strstr(s_reply, "\"default_price\":3") != NULL &&
                   strstr(s_reply, "garbage") == NULL,
               "e<i> beyond n are ignored");
}

static void test_rejected_file_409_reason(void)
{
    TEST_SECTION("a rejected energy_rates.dat: POST is a 409 store_unreadable_at_boot with the rates-only reason");
    fresh();
    TEST_CHECK(post(kGood, -1) == 200, "seed");
    cfg_fs_deinit();
    trh_clean();
    TRH_MKDIR(TRH_BASE);
    TEST_CHECK(cfg_fs_init(TRH_BASE, NULL) == ESP_OK, "remount");
    TEST_CHECK(cfg_fs_write_atomic(ENERGY_RATES_FILE_PATH, "garbage-not-a-record", 20) == ESP_OK, "plant a rejected file");
    energy_rates_cfg_reset_for_test();
    (void)energy_rates_cfg_start();
    s_writes = 0;
    TEST_CHECK(post(kGood, -1) == 409, "the save is refused with 409");
    TEST_CHECK(strstr(s_reply, "\"error\":\"store_unreadable_at_boot\"") != NULL, "the body names store_unreadable_at_boot");
    TEST_CHECK(strstr(s_reply, "discard") != NULL && strstr(s_reply, "restart the controller when no firing is running") != NULL,
               "the reason is the rates text");
    TEST_CHECK(strstr(s_reply, "format") == NULL && strstr(s_reply, "ERASES") == NULL, "no advice to format cfg");
    expect_json_valid("409 body");
}

static void test_escapes_and_full_table(void)
{
    TEST_SECTION("escaping through the whole path, and a 24-entry GET");
    fresh();
    /* currency = quote+backslash, note holds quote, backslash, <, &, and a euro sign */
    TEST_CHECK(post("currency=%22%5C&note=a%22b%5Cc%3C%26%E2%82%AC&default_price=1&n=0", -1) == 200, "tricky text saves");
    TEST_CHECK(get() == 200, "GET");
    expect_json_valid("escaped JSON is valid");
    TEST_CHECK(strstr(s_reply, "\"currency\":\"\\\"\\\\\"") != NULL, "currency: \" and \\ escaped");
    TEST_CHECK(strstr(s_reply, "\"note\":\"a\\\"b\\\\c\\u003c\\u0026\\u20ac\"") != NULL, "note: \", \\, <, & and the euro sign escaped");
    for (const char *p = s_reply; *p; p++) {
        if ((unsigned char)*p >= 0x80u) {
            TEST_CHECK(false, "no raw non-ASCII byte in the body");
            break;
        }
    }
    static char body[ENERGY_RATES_BODY_MAX + 1];
    size_t o = (size_t)snprintf(body, sizeof(body), "currency=%%24&note=&default_price=60000&n=24");
    for (int i = 0; i < 24; i++) {
        o += (size_t)snprintf(body + o, sizeof(body) - o, "&e%d=4095%%2C127%%2C%d%%2C1440%%2C60000", i, 1000 + i);
    }
    TEST_CHECK(post(body, -1) == 200, "a 24-entry table saves");
    TEST_CHECK(get() == 200, "GET with 24 entries");
    printf("   24-entry GET body: %u bytes (buffer %u)\n", (unsigned)strlen(s_reply), (unsigned)ENERGY_RATES_JSON_MAX);
    expect_json_valid("24-entry JSON is valid");
    TEST_CHECK(strstr(s_reply, "{\"months\":4095,\"days\":127,\"start_min\":1023,\"end_min\":1440,\"price\":60000}],") != NULL,
               "the 24th entry is present, order kept");
    cfg_fs_deinit();
    trh_clean();
}

int main(void)
{
    test_registration_and_tiers();
    test_get_default_and_saved();
    test_post_invalid_refused_nothing_saved();
    test_post_accepted_while_firing();
    test_body_limits_and_transport();
    test_rejected_file_409_reason();
    test_escapes_and_full_table();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
