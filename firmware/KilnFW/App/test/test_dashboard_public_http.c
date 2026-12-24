// Host-test coverage (WEBAT): GET /api/dashboard_public from the REAL dashboard_public_http.c with the REAL
// dashboard_json.c json_escape. The zones/aux/kiln-config/autotune accessors and the httpd transport are fakes.
// The body must carry the display subset the dashboard draws and NOTHING from the forbidden list (limits, guard
// and safety thresholds, gains, model, calibration, credentials, network, backup, update/recovery). The route
// tier itself (OPEN) lives in route_tier_table.h and is pinned by tools/check_route_tier_coverage.ps1.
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
#include "../drivers/http/dashboard_public_http.c"

/* ---- fakes ---- */
size_t persist_scratch_test_fail_size;
int persist_scratch_test_fail_nth;
int persist_scratch_test_seen;
static uint8_t f_zone_count;
static char f_name[4][ZONE_NAME_MAX_LEN + 1];
static uint8_t f_thermo[4], f_relay[4], f_ct[4];
static zone_type_t f_type[4];
static char f_relay_name[4][RELAY_NAME_MAX_LEN + 1];
static bool f_aux_enabled[5], f_aux_conflicted[5];
static int32_t f_active_id;
static char f_kiln_name[KILN_CFG_NAME_MAX_LEN + 1];
static bool f_at_active;

uint8_t zones_config_get_thermo_count(void) { return f_zone_count; }
bool zones_config_get_name(uint8_t z, char *out, size_t cap) { if (z >= 4 || cap == 0) return false; snprintf(out, cap, "%s", f_name[z]); return true; }
bool zones_config_get_thermo_mask(uint8_t z, uint8_t *m) { if (z >= 4) return false; *m = f_thermo[z]; return true; }
bool zones_config_get_relay_mask(uint8_t z, uint8_t *m) { if (z >= 4) return false; *m = f_relay[z]; return true; }
bool zones_config_get_ct_mask(uint8_t z, uint8_t *m) { if (z >= 4) return false; *m = f_ct[z]; return true; }
bool zones_config_get_zone_type(uint8_t z, zone_type_t *t) { if (z >= 4) return false; *t = f_type[z]; return true; }
bool zones_config_get_relay_name(uint8_t r, char *out, size_t cap) { if (r < 1 || r > 4 || cap == 0) return false; snprintf(out, cap, "%s", f_relay_name[r - 1]); return true; }
bool aux_outputs_cfg_get(uint8_t r, aux_output_t *out)
{
    if (r < 1 || r > 4) return false;
    memset(out, 0, sizeof(*out));
    out->enabled = f_aux_enabled[r]; /* a conflicted entry is enabled in the fake on purpose: the handler must not rely on the store forcing it off */
    out->conflicted = f_aux_conflicted[r];
    return true;
}
int32_t kiln_cfg_store_get_active_id(void) { return f_active_id; }
bool kiln_cfg_store_get_name(int32_t id, char *out, size_t cap) { if (id < 0 || cap == 0) return false; snprintf(out, cap, "%s", f_kiln_name); return true; }
bool autotune_engine_is_active(void) { return f_at_active; }
const char *DASH_TAG = "dash";
struct dashboard_board_objects s_dash;

/* ---- transport ---- */
static int s_status;
static char s_type[32];
static char s_reply[4096];
static size_t s_reply_len;
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) { (void)r; s_status = atoi(s); return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { (void)r; snprintf(s_type, sizeof(s_type), "%s", t); return ESP_OK; }
esp_err_t httpd_resp_send(httpd_req_t *r, const char *b, ssize_t n)
{
    (void)r;
    s_reply_len = (size_t)snprintf(s_reply, sizeof(s_reply), "%.*s", (int)n, b);
    return ESP_OK;
}
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s) { return httpd_resp_send(r, s, (ssize_t)strlen(s)); }

static void get(void)
{
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    s_status = 200; s_reply[0] = 0; s_reply_len = 0; s_type[0] = 0;
    (void)dashboard_public_get_handler(&req);
}

static void reset(void)
{
    memset(f_name, 0, sizeof(f_name)); memset(f_thermo, 0, sizeof(f_thermo)); memset(f_relay, 0, sizeof(f_relay));
    memset(f_ct, 0, sizeof(f_ct)); memset(f_type, 0, sizeof(f_type)); memset(f_relay_name, 0, sizeof(f_relay_name));
    memset(f_aux_enabled, 0, sizeof(f_aux_enabled)); memset(f_aux_conflicted, 0, sizeof(f_aux_conflicted));
    f_zone_count = 3;
    snprintf(f_name[0], sizeof(f_name[0]), "Top"); snprintf(f_name[1], sizeof(f_name[1]), "Mid"); snprintf(f_name[2], sizeof(f_name[2]), "Bot");
    f_thermo[0] = 1; f_thermo[1] = 2; f_thermo[2] = 4;
    f_relay[0] = 1; f_relay[1] = 2; f_relay[2] = 4;
    f_ct[0] = 1; f_ct[1] = 2; f_ct[2] = 4;
    snprintf(f_relay_name[0], sizeof(f_relay_name[0]), "Top elem"); snprintf(f_relay_name[3], sizeof(f_relay_name[3]), "Vent \"fan\"");
    f_active_id = 2;
    snprintf(f_kiln_name, sizeof(f_kiln_name), "Big kiln");
    f_at_active = false;
    heap_caps_malloc_test_set_fail(false);
}

static bool has(const char *needle) { return strstr(s_reply, needle) != NULL; }

static void test_fields(void)
{
    TEST_SECTION("GET /api/dashboard_public: the display subset");
    reset();
    get();
    TEST_CHECK(s_status == 200 && strstr(s_type, "json") != NULL, "200 JSON");
    TEST_CHECK(s_reply[0] == '{' && s_reply[s_reply_len - 1] == '}', "one JSON object, not truncated");
    TEST_CHECK(has("\"thermo_count\":3"), "zone count");
    TEST_CHECK(has("{\"zone\":0,\"name\":\"Top\",\"zone_type\":0,\"thermo_mask\":1,\"relay_mask\":1,\"ct_mask\":1}"), "zone 0: name, type and the thermocouple, relay and current-sensor mapping");
    TEST_CHECK(has("{\"zone\":2,\"name\":\"Bot\",\"zone_type\":0,\"thermo_mask\":4,\"relay_mask\":4,\"ct_mask\":4}"), "zone 2 mapping");
    TEST_CHECK(has("\"relay_names\":[\"Top elem\",\"\",\"\",\"Vent \\\"fan\\\"\"]"), "relay names, JSON-escaped");
    TEST_CHECK(has("\"aux_relays\":[]"), "no aux output enabled: empty list");
    TEST_CHECK(has("\"kiln_config_name\":\"Big kiln\""), "active kiln config name");
    TEST_CHECK(has("\"autotune_active\":false"), "no autotune notice when idle");
    f_at_active = true;
    get();
    TEST_CHECK(has("\"autotune_active\":true"), "autotune run reported");
}

static void test_edges(void)
{
    TEST_SECTION("GET /api/dashboard_public: edges");
    reset();
    f_active_id = KILN_CFG_NO_ACTIVE_ID;
    get();
    TEST_CHECK(has("\"kiln_config_name\":null") && s_reply[s_reply_len - 1] == '}', "no active kiln config reads null");
    reset();
    f_aux_enabled[3] = true; f_aux_enabled[4] = true; f_aux_conflicted[4] = true;
    get();
    TEST_CHECK(has("\"aux_relays\":[3]"), "only an enabled, non-conflicted aux relay is listed");
    reset();
    f_zone_count = 2; f_type[1] = ZONE_TYPE_ON_OFF;
    get();
    TEST_CHECK(has("\"thermo_count\":2") && !has("\"zone\":2,") && has("\"zone\":1,\"name\":\"Mid\",\"zone_type\":1"), "only the zones that exist; on/off zone typed 1");
    reset();
    f_zone_count = 9;
    get();
    TEST_CHECK(has("\"thermo_count\":3") && !has("\"zone\":3,"), "a zone count past the hardware's channels is clamped");
    reset();
    snprintf(f_name[0], sizeof(f_name[0]), "A\"B\\C<>");
    get();
    TEST_CHECK(has("A\\\"B\\\\C<>"), "a zone name is JSON-escaped");
    reset();
    persist_scratch_test_fail_size = DASH_PUBLIC_JSON_CAP; persist_scratch_test_fail_nth = 1; persist_scratch_test_seen = 0;
    get();
    persist_scratch_test_fail_nth = 0;
    TEST_CHECK(s_status == 500 && has("\"ok\":false"), "response-buffer OOM -> 500 JSON, no crash");
}

static void test_forbidden(void)
{
    TEST_SECTION("GET /api/dashboard_public: nothing from the forbidden list");
    reset();
    f_at_active = true;
    f_aux_enabled[2] = true;
    get();
    /* A worst-case filled document must not carry any key a limit, gain, calibration, secret or recovery control would use. */
    static const char *const banned[] = {
        "max_temp", "max_ramp", "pid_", "model_", "guard", "ceiling", "cal_offset", "tc_type", "normal_current", "hyst", "min_on", "min_off",
        "password", "passwd", "secret", "token", "credential", "ssid", "wifi", "ip_addr", "mac", "backup", "update", "recovery", "ota",
        "trip", "safety", "totp", "session", "key", "limit", "threshold", "gain", "fuzzy", "coupling", "volume", "generation",
    };
    for (size_t i = 0; i < sizeof(banned) / sizeof(banned[0]); i++) {
        char msg[96];
        snprintf(msg, sizeof(msg), "no \"%s\" anywhere in the document", banned[i]);
        TEST_CHECK(!has(banned[i]), msg);
    }
    /* The complete key set, so a new field is a deliberate, reviewed addition. */
    int keys = 0;
    for (const char *p = s_reply; *p; p++) if (*p == ':' ) keys++;
    TEST_CHECK(keys == 1 + 1 + 3 * 6 + 4, "exactly the documented key count (thermo_count, zones[6 keys x 3], relay_names, aux_relays, kiln_config_name, autotune_active)");
    TEST_CHECK(s_reply_len < 600, "small body");
}

int main(void)
{
    test_fields();
    test_edges();
    test_forbidden();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures ? 1 : 0;
}
