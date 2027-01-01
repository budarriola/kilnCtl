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
static float f_cal[4];

uint8_t zones_config_get_thermo_count(void) { return f_zone_count; }
bool zones_config_get_name(uint8_t z, char *out, size_t cap) { if (z >= 4 || cap == 0) return false; snprintf(out, cap, "%s", f_name[z]); return true; }
bool zones_config_get_cal_offset(uint8_t z, float *c) { if (z >= 4) return false; *c = f_cal[z]; return true; }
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
/* AGEFW-2: the published element result (state NONE and not available by default). */
static bool f_ew_avail;
static ew_out_t f_ew;
bool element_watch_get(ew_out_t *out) { *out = f_ew; if (!f_ew_avail) memset(out, 0, sizeof(*out)); return f_ew_avail; }
/* L5: the low-level fit fact. f_low_ok[z] = the zone is a PID heater with a complete model; f_fit[z] = its fit temperature; f_loss[z] = stored loss curve source. */
static bool f_low_ok[4];
static float f_fit[4];
static uint8_t f_loss[4];
static zone_control_mode_t f_mode[4];
/* L6: ct_installed row (0x0109): f_ct_set/f_ct_val; stored normal current per zone. */
static bool f_ct_set; static uint8_t f_ct_val; static float f_norm[4]; static bool f_norm_meas[4];
size_t safety_cfg_store_param_count(void) { return 2; }
bool safety_cfg_store_get_by_index(size_t i, safety_cfg_param_t *out) { memset(out, 0, sizeof(*out)); if (i == 0) { out->param_id = 0x0301; out->set = true; return true; } out->param_id = 0x0109; out->set = f_ct_set; out->value.u8_val = f_ct_val; return true; }
bool zones_config_get_normal_current(uint8_t z, float *a, bool *m) { if (z >= 4) return false; *a = f_norm[z]; *m = f_norm_meas[z]; return true; }
bool zones_config_get_control_mode(uint8_t z, zone_control_mode_t *m) { if (z >= 4) return false; *m = f_mode[z]; return true; }
bool zones_config_get_model(uint8_t z, float *k, float *t, float *d) { if (z >= 4) return false; *k = f_low_ok[z] ? 1000.0f : 0.0f; *t = 600.0f; *d = 60.0f; return true; }
bool zones_config_get_model_fit_context(uint8_t z, float *f, float *a) { if (z >= 4) return false; *f = f_fit[z]; *a = 20.0f; return true; }
bool zones_config_get_loss_model(uint8_t z, uint8_t *s, float *a, float *b, float *ta, float *tl, float *th) { if (z >= 4) return false; *s = f_loss[z]; *a = *b = *ta = *tl = *th = 0.0f; return true; }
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
    memset(f_cal, 0, sizeof(f_cal));
    f_ew_avail = false; memset(&f_ew, 0, sizeof(f_ew));
    memset(f_low_ok, 0, sizeof(f_low_ok)); memset(f_fit, 0, sizeof(f_fit)); memset(f_loss, 0, sizeof(f_loss)); memset(f_mode, 0, sizeof(f_mode));
    f_ct_set = false; f_ct_val = 1; memset(f_norm, 0, sizeof(f_norm)); memset(f_norm_meas, 0, sizeof(f_norm_meas));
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

static void test_low_fit(void)
{
    TEST_SECTION("GET /api/dashboard_public: low_fit_c only on a zone the low-level warning judges (L5)");
    reset();
    f_mode[0] = ZONE_CONTROL_MODE_PID; f_low_ok[0] = true; f_fit[0] = 586.0f;
    f_mode[1] = ZONE_CONTROL_MODE_PID_FUZZY; f_low_ok[1] = true; f_fit[1] = 948.0f; f_loss[1] = 1;   /* a loss curve: not judged */
    f_mode[2] = ZONE_CONTROL_MODE_BANGBANG; f_low_ok[2] = true; f_fit[2] = 700.0f;                  /* not a PID mode: not judged */
    get();
    TEST_CHECK(has("\"ct_mask\":1,\"low_fit_c\":586.0}"), "judged zone: its fit temperature");
    TEST_CHECK(has("\"zone\":1,") && !has("\"ct_mask\":2,\"low_fit_c\"") && !has("\"ct_mask\":4,\"low_fit_c\""), "loss curve or non-PID zone: no key");
    f_loss[1] = 0; f_fit[1] = -273.15f; get();
    TEST_CHECK(!has("\"ct_mask\":2,\"low_fit_c\""), "unknown fit temperature: no key");
    f_low_ok[0] = false; get();
    TEST_CHECK(!has("low_fit_c"), "incomplete model: no key");
    f_low_ok[0] = true; f_type[0] = ZONE_TYPE_ON_OFF; get();
    TEST_CHECK(!has("low_fit_c"), "on/off zone: no key");
}

static void test_ct_off(void)
{
    TEST_SECTION("GET /api/dashboard_public: ct_off_cal only when sensors are off and a zone has a stored normal current (L6)");
    reset();
    f_ct_set = true; f_ct_val = 0; get();
    TEST_CHECK(!has("ct_off_cal"), "sensors off, no stored normal current: no key");
    f_norm[1] = 7.5f; f_norm_meas[1] = true; get();
    TEST_CHECK(has("\"ct_off_cal\":true,\"autotune_active\""), "sensors off and zone 1 calibrated: key");
    f_ct_val = 1; get();
    TEST_CHECK(!has("ct_off_cal"), "sensors installed: no key");
    f_ct_set = false; get();
    TEST_CHECK(!has("ct_off_cal"), "setting never set reads as installed: no key");
    f_ct_set = true; f_ct_val = 0; f_norm_meas[1] = false; get();
    TEST_CHECK(!has("ct_off_cal"), "a value that was never measured does not count");
}

static void test_elements(void)
{
    TEST_SECTION("GET /api/dashboard_public: elements (AGEFW-2)");
    reset();
    get();
    TEST_CHECK(!has("elements"), "nothing published yet: no key");
    f_ew_avail = true; f_ew.state = EW_ST_NONE; get();
    TEST_CHECK(!has("elements"), "published state NONE (no current sensing, no record): no key, so no card");
    f_ew.state = EW_ST_ZONE_WEAKER; f_ew.zone = 2; f_ew.percent = 30; get();
    TEST_CHECK(has(",\"elements\":{\"state\":\"zone_weaker\",\"zone\":2,\"zones\":4,\"percent\":30,\"counted\":0,\"needed\":0,\"stage\":0,\"last_use\":\"none\"}}") && s_reply[s_reply_len - 1] == '}',
               "one zone weaker: the object is the last key and the document stays closed");
    f_ew.state = EW_ST_MEASURING; f_ew.zone = 0; f_ew.percent = 0; f_ew.counted = 2; f_ew.needed = 3; get();
    TEST_CHECK(has("\"elements\":{\"state\":\"measuring\",\"zone\":0,\"zones\":1,\"percent\":0,\"counted\":2,\"needed\":3,"), "measuring: the counters");
    {
        static const struct { uint8_t u; const char *w; } U[] = { {EW_USE_USED, "used"}, {EW_USE_FAULT, "fault"}, {EW_USE_SHORT, "short"}, {EW_USE_SETUP, "setup"}, {EW_USE_OTHER, "other"} };
        int ok = 1;
        f_ew.state = EW_ST_NORMAL; f_ew.zone = 0; f_ew.counted = 0; f_ew.needed = 0;
        for (unsigned i = 0; i < sizeof(U) / sizeof(U[0]); i++) {
            char want[40];
            f_ew.last_use = U[i].u; get();
            snprintf(want, sizeof(want), "\"last_use\":\"%s\"}}", U[i].w);
            if (!has(want)) ok = 0;
        }
        TEST_CHECK(ok, "last_use is published as a word, last in the object");
        f_ew.last_use = 0;
    }
    /* every state, worst-case names, and the forbidden-word scan on the body that now carries the object */
    static const char *const banned[] = { "max_temp", "pid_", "model_", "guard", "ceiling", "normal_current", "password", "secret", "token", "ssid", "wifi", "backup", "update", "recovery", "trip", "safety", "totp", "session", "limit", "threshold", "gain" };
    int all_ok = 1;
    for (uint8_t st = EW_ST_MEASURING; st <= EW_ST_NO_RESULT; st++) {
        f_ew.state = st; f_ew.zone = 2; f_ew.percent = 95; f_ew.counted = 3; f_ew.needed = 3; f_ew.stage = 1; get();
        if (!has("\"elements\":{") || s_reply_len >= DASH_PUBLIC_JSON_CAP) all_ok = 0;
        for (size_t i = 0; i < sizeof(banned) / sizeof(banned[0]); i++) if (has(banned[i])) all_ok = 0;
    }
    TEST_CHECK(all_ok, "every state fits the buffer and adds no forbidden word");
    /* the longest body there is (every name full of characters that double when escaped, every number at its widest): the object is there, whole, and the body closes */
    f_ew.state = EW_ST_ZONE_WEAKER;
    f_zone_count = 3;
    for (int z = 0; z < 4; z++) memset(f_name[z], '"', ZONE_NAME_MAX_LEN);
    for (int r = 0; r < 4; r++) memset(f_relay_name[r], '\\', RELAY_NAME_MAX_LEN);
    memset(f_kiln_name, '"', KILN_CFG_NAME_MAX_LEN);
    f_low_ok[0] = f_low_ok[1] = f_low_ok[2] = true; f_fit[0] = f_fit[1] = f_fit[2] = 900.0f;
    get();
    f_ew.zone = f_ew.zones = f_ew.percent = f_ew.counted = f_ew.needed = f_ew.stage = 255u;
    f_ew.last_use = EW_USE_SHORT;
    get();
    TEST_CHECK(s_status == 200 && has("\"elements\":{\"state\":\"zone_weaker\"") && s_reply_len > 6 && strcmp(s_reply + s_reply_len - 9, "\"short\"}}") == 0,
               "the longest names and numbers: the whole object, the document closed");
    printf("  longest body %u of %u bytes\n", (unsigned)s_reply_len, (unsigned)DASH_PUBLIC_JSON_CAP);
    TEST_CHECK(s_reply_len + 200u < DASH_PUBLIC_JSON_CAP, "at least 200 bytes stay free");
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
    TEST_CHECK(s_reply_len < 600 && !has("elements"), "small body (and no elements object while nothing is published)");
}

static void test_cal_over(void)
{
    TEST_SECTION("GET /api/dashboard_public: cal_over_c only on a zone whose calibration offset is over 25 C (OFFSETWARN)");
    reset();
    f_cal[0] = 25.0f; f_cal[1] = -25.1f; f_cal[2] = 40.0f;
    get();
    TEST_CHECK(has("\"ct_mask\":1}"), "25.0: no key");
    TEST_CHECK(has("\"ct_mask\":2,\"cal_over_c\":25.1}"), "-25.1: the absolute value");
    TEST_CHECK(has("\"ct_mask\":4,\"cal_over_c\":40.0}"), "+40: the absolute value");
    f_thermo[2] = 8; get();
    TEST_CHECK(!has("\"ct_mask\":4,\"cal_over_c\""), "the safety board's thermocouple (8): not judged");
    f_thermo[2] = 0; get();
    TEST_CHECK(!has("\"ct_mask\":4,\"cal_over_c\""), "no thermocouple: not judged");
    reset(); f_cal[0] = 10.0f; get();
    TEST_CHECK(!has("cal_over_c"), "small offsets: no key anywhere");
}

/* OFFSETWARN: the pure rule behind the LCD start line and cal_over_c (drivers/control/cal_offset_warn.h): 25.0 C is fine, 25.1 C warns, negative values count by
 * their absolute value, a zone outside the firing or without a thermocouple is not judged, and a difference shows in F as C*9/5 (25 C = 45 F, never 77 F). */
static void test_cal_offset_rule(void)
{
    char out[160];
    TEST_SECTION("cal_offset_warn.h: the offset rule and the LCD start line (OFFSETWARN)");
    TEST_CHECK(!cal_offset_is_large(25.0f), "25.0 no warning");
    TEST_CHECK(cal_offset_is_large(25.1f), "25.1 warning");
    TEST_CHECK(!cal_offset_is_large(-25.0f) && cal_offset_is_large(-25.1f) && cal_offset_is_large(-50.0f), "negative values by absolute value");
    TEST_CHECK(!cal_offset_is_large(0.0f) && !cal_offset_is_large(NAN), "zero and NaN: no warning");
    const float offs[4] = {10.0f, -30.0f, 40.0f, 26.0f};
    const uint8_t tm[4] = {1, 2, 0, 8};
    TEST_CHECK(cal_offset_large_zones(0x0F, 4, offs, tm) == 0x02, "zone 3 has no thermocouple, zone 4 is the safety board's: only zone 2 judged");
    const uint8_t tm2[4] = {1, 2, 4, 1};
    TEST_CHECK(cal_offset_large_zones(0x0F, 4, offs, tm2) == 0x0E, "several zones");
    TEST_CHECK(cal_offset_large_zones(0x01, 4, offs, tm2) == 0x00, "a zone outside the firing is not judged");
    TEST_CHECK(cal_offset_large_zones(0x00, 4, offs, tm2) == 0x00, "profile zone mask 0 means no zone (the web start check says the same)");
    TEST_CHECK(cal_offset_large_zones(0x0E, 3, offs, tm2) == 0x06, "zones past the count are not judged");
    TEST_CHECK(cal_offset_warn_line(out, sizeof(out), 0, offs, false) == 0 && out[0] == '\0', "none: empty line");
    cal_offset_warn_line(out, sizeof(out), 0x02, offs, false);
    TEST_CHECK(strcmp(out, "Zone 2 offset -30 C is over 25 C: check the thermocouple. The firing may stop by itself.") == 0, "one zone, Celsius, exact text");
    cal_offset_warn_line(out, sizeof(out), 0x04, offs, true);
    TEST_CHECK(strcmp(out, "Zone 3 offset +72 F is over 45 F: check the thermocouple. The firing may stop by itself.") == 0, "Fahrenheit shows a difference: 40 C = 72 F, limit 45 F");
    TEST_CHECK(strstr(out, "77") == NULL, "never the absolute 77 F");
    cal_offset_warn_line(out, sizeof(out), 0x0E, offs, false);
    TEST_CHECK(strcmp(out, "Zones 2, 3, 4: offsets over 25 C; check the thermocouples. The firing may stop by itself.") == 0, "several zones, one line");
    char small[20];
    size_t n = cal_offset_warn_line(small, sizeof(small), 0x02, offs, false);
    TEST_CHECK(n < sizeof(small) && strlen(small) == n, "a short buffer is cut and terminated");
}

int main(void)
{
    test_fields();
    test_edges();
    test_low_fit();
    test_cal_over();
    test_cal_offset_rule();
    test_ct_off();
    test_elements();
    test_forbidden();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures ? 1 : 0;
}
