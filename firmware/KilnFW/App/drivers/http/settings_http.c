#include "settings_http.h"
#include "http_auth_http.h" // kiln_http_register() -- WEB_AUTH_PLAN.md section 5

#include <stdint.h>
#include <math.h>
#include <stdlib.h>

#include "esp_log.h"

#include "cooling_cfg.h"
#include "profile_executor.h" /* TIMELIMIT: the executor holds the copy of the longest-firing limit */
#include "display_power_cfg.h"
#include "display_power_policy.h"
#include "http_form.h"
#include "cfg_fs_refusal_http.h"
#include "time_sync.h"
#include "web_encoding.h"
#include "wifi_provision_http.h"

static const char *TAG = "settings_http";

/* Embedded via EMBED_TXTFILES, pre-gzipped at configure time by
 * App/drivers/CMakeLists.txt -- same convention as every other *_page.html
 * in this component (see web_encoding.h's header comment for the flash-
 * budget reasoning that makes gzip the only stored representation). */
extern const uint8_t settings_page_html_gz_start[] asm("_binary_settings_page_html_gz_start");
extern const uint8_t settings_page_html_gz_end[] asm("_binary_settings_page_html_gz_end");
extern const uint8_t settings_display_page_html_gz_start[] asm("_binary_settings_display_page_html_gz_start");
extern const uint8_t settings_display_page_html_gz_end[] asm("_binary_settings_display_page_html_gz_end");
extern const uint8_t rates_page_html_gz_start[] asm("_binary_rates_page_html_gz_start");
extern const uint8_t rates_page_html_gz_end[] asm("_binary_rates_page_html_gz_end");

/* Same content-negotiation shape as diagnostics_http.c's send_gz_page():
 * web_client_accepts_gzip() covers the "no Accept-Encoding header" (legal,
 * served gzip per RFC 9110 s12.5.3) and "header present but excludes gzip"
 * (406, since this server keeps no uncompressed copy) cases; see
 * web_encoding.h for the full rationale. One tiny helper instead of two
 * near-identical handlers differing only in which *_gz_start/_end pair and
 * page name they use. */
static esp_err_t send_gz_page(httpd_req_t *req, const char *page_name, const uint8_t *start, const uint8_t *end)
{
    if (!web_client_accepts_gzip(req)) {
        return web_send_gzip_not_acceptable(req, TAG, page_name);
    }
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    web_set_asset_cache_headers(req);
    return httpd_resp_send(req, (const char *)start, (size_t)(end - start));
}

static esp_err_t settings_page_get_handler(httpd_req_t *req)
{
    return send_gz_page(req, "settings_page.html", settings_page_html_gz_start, settings_page_html_gz_end);
}

/* GET /settings/display -- the theme + °C/°F preferences, split out of
 * /settings 2026-08-22. Owner report: "both display theme and reset menu
 * items take me to the same page" -- nav.js's menu always had two separate
 * entries for these, but both used to point at /settings (one at #display,
 * one at #danger), so either menu choice landed on the same document. This
 * route gives Display its own destination; /settings keeps the Danger zone
 * and its own #danger entry still resolves there. */
static esp_err_t settings_display_page_get_handler(httpd_req_t *req)
{
    return send_gz_page(req, "settings_display_page.html", settings_display_page_html_gz_start,
                        settings_display_page_html_gz_end);
}

/* GET /settings/rates -- the electricity-rate editor (docs/ENERGY_RATES.md, package r2). Static page; the data is GET/POST /api/rates. */
static esp_err_t settings_rates_page_get_handler(httpd_req_t *req)
{
    return send_gz_page(req, "rates_page.html", rates_page_html_gz_start, rates_page_html_gz_end);
}

/* POST /api/settings/tz -- 2026-08-30, PROFILES.md "Scheduled start +
 * candling": the write side of time_sync.c's persisted POSIX TZ string.
 * Same bounded-body-then-validate-then-commit shape every other settings
 * POST in this codebase uses (dashboard_http.c's unit_pref_post_handler,
 * zones_http.c's zones_post_handler). "Refuse, never clamp": a body that is
 * missing, oversized, or fails time_sync_tz_is_valid() is refused outright
 * with 400 -- nothing here truncates or substitutes a guess. The real gate
 * is time_sync_set_tz() itself (it re-validates independently); this
 * handler's own length/emptiness check exists only to give a clear 400
 * before ever calling into that module, not as the authoritative check. */
#define TZ_BODY_MAX 96 /* "tz=<=63 printable bytes>" plus headroom over the ~67-byte worst case */

static esp_err_t settings_tz_post_handler(httpd_req_t *req)
{
    if (cfg_fs_http_refuse_if_unmounted(req)) {
        return ESP_OK;
    }
    if (req->content_len <= 0 || req->content_len > TZ_BODY_MAX) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body missing or too large");
        return ESP_OK;
    }

    char body[TZ_BODY_MAX + 1];
    size_t received = 0;
    while (received < (size_t)req->content_len) {
        int ret = httpd_req_recv(req, body + received, req->content_len - received);
        if (ret <= 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body read failed");
            return ESP_OK;
        }
        received += (size_t)ret;
    }
    body[received] = '\0';

    char tz_val[TIME_SYNC_TZ_MAX_LEN + 1];
    int tz_len = http_form_find_field(body, "tz", tz_val, sizeof(tz_val));
    /* http_form_find_field() returns -2 for a value that did not fit
     * tz_val's capacity -- refuse outright, same "reject, don't truncate"
     * discipline as every other field parser in this codebase (see
     * zones_http.c's parse_zone_fields() comment on the same -2 case). A
     * present-but-empty "tz=" (tz_len == 0) and a missing "tz" field
     * (tz_len == -1) are both refused too: time_sync_tz_is_valid() would
     * reject an empty string anyway, but failing fast here with a clearer
     * message is worth the one extra branch. */
    if (tz_len <= 0 || !time_sync_tz_is_valid(tz_val)) {
        /* time_sync_tz_is_valid() requires actual POSIX TZ grammar, not
         * just printable ASCII -- an IANA name like "America/Chicago" is
         * refused here, not silently accepted and then ignored by tzset()
         * (Finding 2). */
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                             "tz must be a POSIX TZ rule (e.g. EST5EDT,M3.2.0,M11.1.0), not an IANA zone name");
        return ESP_OK;
    }

    esp_err_t err = time_sync_set_tz(tz_val);
    if (err != ESP_OK) {
        /* time_sync_set_tz() only returns non-OK for the same validation
         * failure already checked above (defense in depth) or a persist
         * failure it has already applied live and logged -- either way the
         * live value took effect, so this is reported as an error to the
         * client rather than silently swallowed, but is not a 500: the
         * board is in a consistent (if not-yet-persisted) state. */
        return cfg_fs_http_persist_failed_for(req, TIME_SYNC_TZ_FILE_PATH, err);
    }

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

/* GET /api/settings/display_power -- current brightness/idle-timeout/
 * keep-on-while-firing/display-on-error settings, owner request 2026-09-04.
 * Read side only: this settings page's JS fetches this once on load to
 * populate the form, same "one-time initial read" shape as app.js's own
 * GET /api/status fetch for kcUnit. brightness_inert now follows
 * CONFIG_KILNCTL_BACKLIGHT_PWM_ENABLE (be02d34 turned the Kconfig symbol on
 * and wired the ON duty to follow the brightness setting -- see
 * backlight_pwm.c's own #if CONFIG_KILNCTL_BACKLIGHT_PWM_ENABLE block) rather
 * than the hardcoded `true` this used to be from when the backlight
 * flying-wire bodge and its hardware verification were still pending. */
#if CONFIG_KILNCTL_BACKLIGHT_PWM_ENABLE
#define SETTINGS_HTTP_BRIGHTNESS_INERT_JSON "false"
#else
#define SETTINGS_HTTP_BRIGHTNESS_INERT_JSON "true"
#endif
static esp_err_t settings_display_power_get_handler(httpd_req_t *req)
{
    char json[224]; /* COOLING: +32 B for safe_open_c; TIMELIMIT: +24 B */
    int n = snprintf(json, sizeof(json),
                     "{\"brightness_percent\":%u,\"timeout_setting\":%u,\"keep_on_while_firing\":%s,"
                     "\"display_on_error\":%s,\"brightness_inert\":" SETTINGS_HTTP_BRIGHTNESS_INERT_JSON ",\"safe_open_c\":%.1f,\"firing_limit_h\":%u}",
                     (unsigned)display_power_cfg_brightness_percent(),
                     (unsigned)display_power_cfg_timeout_setting(),
                     display_power_cfg_keep_on_while_firing() ? "true" : "false",
                     display_power_cfg_display_on_error() ? "true" : "false",
                     (double)cooling_cfg_safe_open_dc() / 10.0, (unsigned)cooling_cfg_firing_limit_h());
    if (n < 0 || (size_t)n >= sizeof(json)) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "response too large");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

/* POST /api/settings/display_power -- form body
 * "brightness=<0-100>&timeout=<0-5>&keep_on_while_firing=<0|1>&display_on_error=<0|1>",
 * same bounded-body-then-validate-then-commit shape as settings_tz_post_
 * handler above (and zones_http.c's zones_post_handler). All four fields
 * are posted together every time (the settings page's one form) and either
 * all apply or none do -- see display_power_cfg_set()'s "reject invalid
 * outright, never partially apply" contract. `timeout` is the raw
 * display_timeout_setting_t ordinal (0=1min .. 5=Never), not milliseconds --
 * the page's <select> posts the same ordinal display_power_policy.h defines,
 * so there is exactly one place (that header) that has to agree with the
 * dropdown's option order. */
#define DISPLAY_POWER_BODY_MAX 160

static esp_err_t settings_display_power_post_handler(httpd_req_t *req)
{
    if (cfg_fs_http_refuse_if_unmounted(req)) {
        return ESP_OK;
    }
    if (req->content_len <= 0 || req->content_len > DISPLAY_POWER_BODY_MAX) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body missing or too large");
        return ESP_OK;
    }

    char body[DISPLAY_POWER_BODY_MAX + 1];
    size_t received = 0;
    while (received < (size_t)req->content_len) {
        int ret = httpd_req_recv(req, body + received, req->content_len - received);
        if (ret <= 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body read failed");
            return ESP_OK;
        }
        received += (size_t)ret;
    }
    body[received] = '\0';

    char field[16];
    /* TIMELIMIT (owner 2026-12-31): the longest firing in whole hours, 1..168. May come alone (the dashboard's change) or with the display fields. Refused with a plain text when it is not
     * a whole number in range, or when a firing runs and already has that many hours behind it (the firing is never ended by a settings change). Checked before anything is applied. */
    uint8_t limit_h = 0;
    bool have_limit = false;
    {
        char lf[8];
        const int ll = http_form_find_field(body, "firing_limit_h", lf, sizeof(lf));
        if (ll != -1) { /* -1 = not sent; an empty (0) or too long (-2) value is refused like any other bad one, never ignored */
            if (ll <= 0 || !cooling_cfg_parse_firing_limit_h(lf, &limit_h)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "The longest firing must be a whole number of hours from 1 to 168.");
                return ESP_OK;
            }
            if (profile_executor_run_limit_refuses(limit_h)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "The firing has already run that long. Choose a longer time.");
                return ESP_OK;
            }
            have_limit = true;
        }
    }
    if (have_limit && http_form_find_field(body, "brightness", field, sizeof(field)) <= 0) { /* the limit alone */
        esp_err_t lerr = cooling_cfg_set_firing_limit_h(limit_h);
        if (lerr != ESP_OK) return cfg_fs_http_persist_failed_for(req, COOLING_CFG_FILE_PATH, lerr);
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":true}");
    }
    int br_len = http_form_find_field(body, "brightness", field, sizeof(field));
    long brightness_raw = 0;
    if (br_len <= 0 || !http_form_parse_long(field, br_len, -2147483647L, 2147483647L, &brightness_raw)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "brightness field missing or invalid");
        return ESP_OK;
    }

    int to_len = http_form_find_field(body, "timeout", field, sizeof(field));
    long timeout_raw = 0;
    if (to_len <= 0 || !http_form_parse_long(field, to_len, -2147483647L, 2147483647L, &timeout_raw)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "timeout field missing or invalid");
        return ESP_OK;
    }

    if (http_form_find_field(body, "keep_on_while_firing", field, sizeof(field)) <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "keep_on_while_firing field missing or invalid");
        return ESP_OK;
    }
    bool keep_on_while_firing = (field[0] == '1');

    if (http_form_find_field(body, "display_on_error", field, sizeof(field)) <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "display_on_error field missing or invalid");
        return ESP_OK;
    }
    bool display_on_error = (field[0] == '1');

    /* COOLING: optional safe opening temperature, degrees C (the page converts from the selected unit), 37.8..148.9 (100..300 F).
     * Refused (400) outside the range, nothing applied; an unchanged value writes nothing. Checked BEFORE the display settings are
     * applied so a bad value leaves everything as it was. */
    int16_t safe_dc = 0;
    bool have_safe = false;
    {
        char sf[16];
        const int sl = http_form_find_field(body, "safe_open_c", sf, sizeof(sf));
        if (sl > 0) {
            if (!cooling_cfg_parse_safe_open_c(sf, &safe_dc)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "the safe opening temperature must be 37.8-148.9 C (100-300 F)");
                return ESP_OK;
            }
            have_safe = true;
        }
    }

    /* Refuse, never clamp -- same discipline as settings_tz_post_handler.
     * display_power_cfg_set() re-validates independently (defense in
     * depth); these bounds checks exist only to give a clear 400 before
     * ever calling into it. */
    if (brightness_raw < 0 || brightness_raw > 100) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "brightness must be 0-100");
        return ESP_OK;
    }
    if (timeout_raw < 0 || timeout_raw >= DISPLAY_TIMEOUT_COUNT) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "timeout must be 0-5 (1/5/10/15/60 min or Never)");
        return ESP_OK;
    }

    esp_err_t err = display_power_cfg_set((uint8_t)brightness_raw, (display_timeout_setting_t)timeout_raw,
                                          keep_on_while_firing, display_on_error);
    if (err != ESP_OK) {
        /* display_power_cfg_set() applies live before attempting to persist
         * (see its own comment) -- a non-OK here means the values took
         * effect for the rest of this boot but a save failed, same
         * "consistent but not-yet-persisted" reporting as the tz handler. */
        return cfg_fs_http_persist_failed_for(req, DISPLAY_POWER_FILE_PATH, err);
    }
    if (have_safe) {
        err = cooling_cfg_set_safe_open_dc(safe_dc);
        if (err != ESP_OK) {
            return cfg_fs_http_persist_failed_for(req, COOLING_CFG_FILE_PATH, err);
        }
    }
    if (have_limit) {
        err = cooling_cfg_set_firing_limit_h(limit_h);
        if (err != ESP_OK) return cfg_fs_http_persist_failed_for(req, COOLING_CFG_FILE_PATH, err);
    }

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

esp_err_t settings_http_start(void)
{
    cooling_cfg_set_limit_listener(profile_executor_set_run_limit_h); /* TIMELIMIT: the longest firing lives in cooling.dat too; the executor reads its copy every tick (set at start and at every change) */
    (void)cooling_cfg_start(); /* COOLING: the safe opening temperature lives in cooling.dat. Before the server check: a firing started on the LCD of a board without its web server keeps the user's limit */

    httpd_handle_t server = wifi_provision_http_get_server();
    if (!server) {
        ESP_LOGE(TAG, "no HTTP server -- wifi_provision_http_start() must run first");
        return ESP_ERR_INVALID_STATE;
    }

    /* Loaded here rather than added as a new call in main.c: this module
     * already owns the one call site (this function) app_main invokes for
     * every other piece of settings-page state, and settings_http_start()
     * itself still runs from app_main's own task before the scheduler has
     * started any other task -- same "init-time only" call-site reasoning
     * flash_worker_lint.py's allowlist records for display_power_cfg.c
     * (this call doesn't write flash, only reads it, but keeping the start()
     * call next to display_power_cfg_set()'s only caller keeps the whole
     * module's lifecycle in one file). Non-fatal on failure, same as every
     * other *_cfg_start() in this codebase -- logs internally and leaves the
     * safe defaults in place. */
    display_power_cfg_start();

    static const httpd_uri_t settings_uri = {
        .uri = "/settings", .method = HTTP_GET, .handler = settings_page_get_handler,
    };
    static const httpd_uri_t display_uri = {
        .uri = "/settings/display", .method = HTTP_GET, .handler = settings_display_page_get_handler,
    };
    static const httpd_uri_t rates_uri = {
        .uri = "/settings/rates", .method = HTTP_GET, .handler = settings_rates_page_get_handler,
    };
    static const httpd_uri_t tz_uri = {
        .uri = "/api/settings/tz", .method = HTTP_POST, .handler = settings_tz_post_handler,
    };
    static const httpd_uri_t display_power_get_uri = {
        .uri = "/api/settings/display_power", .method = HTTP_GET, .handler = settings_display_power_get_handler,
    };
    static const httpd_uri_t display_power_post_uri = {
        .uri = "/api/settings/display_power", .method = HTTP_POST, .handler = settings_display_power_post_handler,
    };

    esp_err_t err = kiln_http_register(server, &settings_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_register_uri_handler(/settings) failed: %s", esp_err_to_name(err));
        return err;
    }
    err = kiln_http_register(server, &display_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_register_uri_handler(/settings/display) failed: %s", esp_err_to_name(err));
        return err;
    }
    err = kiln_http_register(server, &rates_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_register_uri_handler(/settings/rates) failed: %s", esp_err_to_name(err));
        return err;
    }
    err = kiln_http_register(server, &tz_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_register_uri_handler(/api/settings/tz) failed: %s", esp_err_to_name(err));
        return err;
    }
    err = kiln_http_register(server, &display_power_get_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_register_uri_handler(GET /api/settings/display_power) failed: %s",
                 esp_err_to_name(err));
        return err;
    }
    err = kiln_http_register(server, &display_power_post_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_register_uri_handler(POST /api/settings/display_power) failed: %s",
                 esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "settings/display/timezone pages up");
    return ESP_OK;
}
