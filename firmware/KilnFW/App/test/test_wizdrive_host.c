// test_wizdrive_host.c -- WIZDRIVE proposal: the real HTTP handlers (zones, setup progress, settings) on the real stores behind a tiny
// loopback HTTP front (127.0.0.1 only), so the real wizard page scripts can be driven from a browser engine.
//   wizdrive_host <settings dir> <port> <web dir>      serve until the process is killed
// Reuses every stub of test_backup_real_stores.c (hardware, flash worker, interlocks); it is included, not copied.
#define RT_REAL_SAFETY_STORE 1
#define main bk_main
#define kiln_http_register bk_kiln_http_register_unused
#define httpd_req_get_hdr_value_str bk_hdr_unused
#define httpd_resp_set_hdr bk_set_hdr_unused
#include "test_backup_real_stores.c"
#undef main
#undef kiln_http_register
#undef httpd_req_get_hdr_value_str
#undef httpd_resp_set_hdr

#include <winsock2.h>
#include "fake_time.h"
#include "fake_sysinfo.h"
#include "setup_progress_http.h"
#include "settings_http.h"
#include "http_auth_http.h"
#include "web_auth_login_http.h"
#include "security_http.h"
#include "auth_totp_http.h"
#include "web_auth_session_status_http.h"
#include "security_backend_web_auth.h"
#include "web_auth_store.h"
#include "readiness_http.h"
#include "dashboard_http_internal.h"
#include "factory_reset.h"
#include "safety_cfg_http.h"
void wiz_pico_refetch(SafetyLinkClass *link);
void wiz_pico_set_link(bool up, bool peer_known);
unsigned wiz_autotune_started_mask(void);
esp_err_t autotune_start_post_handler(httpd_req_t *req);
static SafetyLinkClass *wiz_link(void) { static char dummy[64]; return (SafetyLinkClass *)dummy; }
void wiz_time_advance(long long s);
void wiz_sync_clock(void);

/* ---- what readiness_http.c reads from hardware: a healthy, idle board with a Pico that answers ---------------------- */
#include "crash_report.h"
#include "ct_verify_store.h"
#include "estop_verification.h"
#include "nvs_report.h"
#include "pico_auto_update_state.h"
#include "startup_faults.h"
#include "ct_leak_alarm.h"
#include "wifi_prov.h"
#include "dashboard_http.h"
#include "http_auth_http.h"
#include "safety_cfg_write.h"
PAGE(readiness_page_html_gz)
const char *DASH_TAG = "dash";
struct dashboard_board_objects s_dash;
void uart_log_bridge_set_safety_relay_level(uint8_t l) { (void)l; }
esp_err_t safety_link_send_set_log_level(void *k, uint8_t l) { (void)k; (void)l; return ESP_OK; }
bool boot_guard_is_recovery_mode(void) { return false; }
bool cfg_fs_mount_format_confirmation_pending(void) { return false; }
bool crash_report_get(crash_report_record_t *o) { (void)o; return false; }
void ct_leak_alarm_describe(char *o, unsigned n) { if (o && n) o[0] = 0; }
bool ct_leak_alarm_is_active(void) { return false; }
int ct_verify_current_fact(void) { return 0; }
void dashboard_http_get_hw_ready(bool *a, bool *b, bool *c) { *a = *b = *c = true; }
void dashboard_http_get_safety_context_health(bool *l, bool *d, uint8_t *age) { *l = true; *d = true; *age = 1; }
void dashboard_http_get_safety_link_heard(bool *l, bool *h) { *l = true; *h = true; }
void dashboard_http_get_safety_trip(bool *l, uint16_t *m) { *l = true; *m = 0; }
static bool s_wiz_estop = true;
static int s_wiz_pressed = -1; /* what the status stand-in reports for the button: -1 no answer, 0 not pressed, 1 pressed */
static bool s_wiz_seen = false; /* the board's own "seen pressed" flag: set when the input reads pressed, used up by a confirmation */
bool estop_verification_is_verified(void) { return s_wiz_estop; }
bool estop_verification_allows_start(void) { return s_wiz_estop; }
bool estop_verification_seen_pressed(void) { return s_wiz_seen; }
const char *estop_verification_safety_old_words(void) { return NULL; } /* the wizard host has a current safety processor */
const nvs_report_section_t *nvs_report_get(size_t *n) { if (n) *n = 0; return NULL; }
bool pico_auto_update_state_decision_is_match(void) { return true; }
bool pico_auto_update_state_is_blocking(void) { return false; }
bool pico_auto_update_state_is_post_install_hold(void) { return false; }
bool pico_auto_update_state_is_warning(void) { return false; }
const char *pico_auto_update_state_last_decision(void) { return ""; }
const char *pico_auto_update_state_reason(void) { return ""; }
const char *pico_auto_update_state_warning_reason(void) { return ""; }
unsigned startup_fault_count(void) { return 0; }
const char *startup_fault_impact(startup_fault_t id) { (void)id; return ""; }
bool startup_fault_is_set(startup_fault_t id) { (void)id; return false; }
unsigned startup_fault_summarize(char *o, size_t n) { if (o && n) o[0] = 0; return 0; }
wifi_prov_mode_t wifi_prov_get_mode(void) { return (wifi_prov_mode_t)0; }
esp_err_t wifi_prov_get_saved_networks(wifi_prov_saved_network_t *o, size_t m, size_t *n) { (void)o; (void)m; if (n) *n = 1; return ESP_OK; }
PAGE(rates_page_html_gz)
PAGE(settings_display_page_html_gz)
PAGE(settings_page_html_gz)

#define MAX_ROUTES 128
static struct { const char *uri; int method; httpd_uri_handler_t fn; void *ctx; } s_routes[MAX_ROUTES];
static int s_nroutes;
esp_err_t httpd_register_uri_handler(httpd_handle_t s, const httpd_uri_t *u)
{
    (void)s;
    if (s_nroutes < MAX_ROUTES) { s_routes[s_nroutes].uri = u->uri; s_routes[s_nroutes].method = (int)u->method; s_routes[s_nroutes].fn = u->handler; s_routes[s_nroutes].ctx = u->user_ctx; s_nroutes++; }
    return ESP_OK;
}
/* the request being served: raw header block, the caller's address (X-Test-IP, default 127.0.0.1) */
static const char *s_raw_hdrs;
static char s_resp_hdrs[2048];
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *f, const char *v)
{
    (void)r;
    if (!strcmp(f, "X-Kiln-Partial-Write")) out_add("[PARTIAL]", 9);
    size_t l = strlen(s_resp_hdrs);
    snprintf(s_resp_hdrs + l, sizeof(s_resp_hdrs) - l, "%s: %s\r\n", f, v);
    return ESP_OK;
}
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *f, char *v, size_t n)
{
    (void)r;
    if (!strcmp(f, "X-Kiln-Config-Dry-Run")) return ESP_ERR_NOT_FOUND;
    size_t fl = strlen(f);
    for (const char *p = s_raw_hdrs; p && *p; ) {
        const char *e = strstr(p, "\r\n");
        if (!e) break;
        if ((size_t)(e - p) > fl + 1 && p[fl] == ':' && !_strnicmp(p, f, fl)) {
            const char *q = p + fl + 1; while (*q == ' ') q++;
            size_t l = (size_t)(e - q); if (l >= n) return ESP_ERR_HTTPD_RESULT_TRUNC;
            memcpy(v, q, l); v[l] = 0; return ESP_OK;
        }
        p = e + 2;
    }
    return ESP_ERR_NOT_FOUND;
}
size_t httpd_req_get_hdr_value_len(httpd_req_t *r, const char *f) { char b[1200]; return httpd_req_get_hdr_value_str(r, f, b, sizeof(b)) == ESP_OK ? strlen(b) : 0; }
int httpd_req_to_sockfd(httpd_req_t *r) { (void)r; return 1; }
void ota_http_get_client_ip(httpd_req_t *r, char *o, size_t n) { char b[48]; if (httpd_req_get_hdr_value_str(r, "X-Test-IP", b, sizeof(b)) != ESP_OK) strcpy(b, "127.0.0.1"); snprintf(o, n, "%s", b); }
bool ota_http_get_client_ip_checked(httpd_req_t *r, char *o, size_t n) { ota_http_get_client_ip(r, o, n); return true; }
bool wifi_prov_is_unprovisioned(void) { return false; }
bool wifi_prov_request_arrived_on_ap(int fd) { (void)fd; return false; }
const char *wifi_prov_get_ap_ssid(void) { return "kilnctl-setup"; }
const char *wifi_prov_get_ap_password(void) { return "invented-ap-pass"; }
esp_err_t wifi_prov_get_cached_sta_ip_netmask(char *ip, size_t ic, char *nm, size_t nc) { snprintf(ip, ic, "192.168.1.50"); snprintf(nm, nc, "255.255.255.0"); return ESP_OK; }
void ui_lcd_lock_force_lock(void) {}
esp_err_t mdns_hostname_get(char *h) { strcpy(h, "kilnctl"); return ESP_OK; }
psa_status_t g_stub_psa_import_key_result = PSA_SUCCESS;
PAGE(login_page_html_gz)
PAGE(security_page_html_gz)


/* ---- what factory_reset.c needs from a device: the real code runs, only the flash format and the reboot are stood in ---- */
#include "ota_state.h"
#include "esp_wifi.h"
int g_stub_wifi_set_storage_calls = 0;
wifi_storage_t g_stub_wifi_last_storage = WIFI_STORAGE_FLASH;
int g_stub_wifi_restore_calls = 0;
bool relay_authority_heat_sweep_active(void) { return false; }
void relay_authority_reset_in_flight_end(void) {}
void relay_authority_reset_job_enter(void) {}
void relay_authority_reset_job_exit(void) {}
bool relay_authority_reset_try_begin(bool e) { (void)e; return true; }
esp_err_t legacy_default_nvs_erase_kiln(void) { return ESP_OK; }
esp_err_t legacy_default_nvs_erase_profiles(void) { return ESP_OK; }
esp_err_t legacy_default_nvs_erase_wifi(void) { return ESP_OK; }
void autotune_az_persist_erase_for_reset(void) {}
void hal_wdt_reboot(void) { printf("REBOOT requested\n"); fflush(stdout); }
esp_err_t crash_report_clear(void) { return ESP_OK; }
void firing_stats_cache_invalidate_all(void) {}
ota_interlock_result_t ota_http_check_reset_interlocks(bool ack, char *why, size_t n) { (void)ack; if (why && n) why[0] = 0; return OTA_INTERLOCK_OK; }
/* "format the cfg partition": every file in the settings directory is deleted, as a format leaves it empty */
esp_err_t cfg_fs_confirm_format_device(void)
{
    static cfg_fs_entry_t ents[128]; size_t n = 0;
    if (cfg_fs_list("", ents, 128, &n) != ESP_OK) return ESP_FAIL;
    for (size_t i = 0; i < n; i++) (void)cfg_fs_delete(ents[i].name);
    return ESP_OK;
}

static const char *mime(const char *p)
{
    size_t n = strlen(p);
    if (n > 5 && !strcmp(p + n - 5, ".html")) return "text/html";
    if (n > 3 && !strcmp(p + n - 3, ".js")) return "application/javascript";
    if (n > 4 && !strcmp(p + n - 4, ".css")) return "text/css";
    return "application/octet-stream";
}
static void send_all(SOCKET c, const char *b, size_t n) { while (n) { int k = send(c, b, (int)n, 0); if (k <= 0) return; b += k; n -= (size_t)k; } }
static void reply(SOCKET c, const char *status, const char *type, const char *body, size_t n)
{
    char h[3200];
    int k = snprintf(h, sizeof(h), "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n%s\r\n", status, type, n, s_resp_hdrs);
    s_resp_hdrs[0] = 0;
    send_all(c, h, (size_t)k);
    send_all(c, body, n);
}
static bool serve_file(SOCKET c, const char *web, const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", web, name);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    static char buf[1 << 20];
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    reply(c, "200 OK", mime(path), buf, n);
    return true;
}
/* stubs for what this front does not host: shaped like the real answers an empty, healthy board gives */
static const char *stub_json(const char *path)
{
    if (!strcmp(path, "/api/profile_exec")) return "{\"state\":\"idle\",\"active\":false}";
    if (!strcmp(path, "/api/status")) {
        /* channels[] and safety_temp_c are the serializer's real output, pinned by test_dashboard_status_http.c against
         * fixtures/status_live_temps.json; the fixture is read here so the walk never uses a hand-made shape. */
        static char st[1200]; char fx[900] = {0}; char fp[500];
        snprintf(fp, sizeof(fp), "%s", __FILE__);
        char *sl = strrchr(fp, '\\'); char *sl2 = strrchr(fp, '/'); if (sl2 > sl) sl = sl2;
        snprintf(sl ? sl + 1 : fp, sizeof(fp) - (size_t)(sl ? sl + 1 - fp : 0), "fixtures/status_live_temps.json");
        FILE *ff = fopen(fp, "rb"); size_t fn = ff ? fread(fx, 1, sizeof(fx) - 1, ff) : 0; if (ff) fclose(ff); fx[fn] = 0;
        const char *inner = fx[0] == '{' ? fx + 1 : fx; size_t il = strlen(inner); if (il && inner[il - 1] == '}') fx[fn - 1] = 0;
        snprintf(st, sizeof(st), "{\"state\":\"idle\",\"temp_c\":21.0,\"temp_unit\":\"%s\",\"time_tz\":\"PST8PDT,M3.2.0,M11.1.0\",\"estop_pressed\":%s,\"estop_seen\":%s,%s}", unit_pref_get() == UNIT_PREF_FAHRENHEIT ? "F" : "C", s_wiz_pressed < 0 ? "null" : (s_wiz_pressed ? "true" : "false"), s_wiz_seen ? "true" : "false", inner);
        return st;
    }
    if (!strcmp(path, "/api/estop/verify")) { s_wiz_estop = true; return "{\"ok\":true}"; }
    if (!strcmp(path, "/api/auth/session")) return "{\"auth_enabled\":false,\"authenticated\":true}";
    if (!strcmp(path, "/api/auth/config")) return "{\"web_auth_enabled\":false}";
    return NULL;
}
static void handle(SOCKET c, const char *web)
{
    static char req[1 << 16];
    int got = 0, hdr_end = -1;
    while (got < (int)sizeof(req) - 1) {
        int k = recv(c, req + got, (int)sizeof(req) - 1 - got, 0);
        if (k <= 0) break;
        got += k;
        req[got] = 0;
        char *e = strstr(req, "\r\n\r\n");
        if (e) { hdr_end = (int)(e - req) + 4; break; }
    }
    if (hdr_end < 0) return;
    char meth[8] = "", path[256] = "";
    sscanf(req, "%7s %255s", meth, path);
    long long clen = 0;
    const char *cl = strstr(req, "Content-Length:");
    if (!cl) cl = strstr(req, "content-length:");
    if (cl) clen = atoll(cl + 15);
    while (got - hdr_end < clen && got < (int)sizeof(req) - 1) {
        int k = recv(c, req + got, (int)sizeof(req) - 1 - got, 0);
        if (k <= 0) break;
        got += k;
    }
    req[got] = 0;
    { static ULONGLONG last; ULONGLONG now = GetTickCount64(); if (last && now > last) fake_time_advance_ms((uint32_t)(now - last)); last = now; }
    if (!strncmp(path, "/__factory_reset", 16)) { /* the REAL factory_reset_execute(), then what a reboot does for the stores */
        esp_err_t e = factory_reset_execute(FACTORY_RESET_SCOPE_ALL);
        (void)zones_http_start();
        char b[64]; int k = snprintf(b, sizeof(b), "{\"err\":%d,\"tp\":%d}", (int)e, (int)s_zones.cfg.timing_profile_count);
        reply(c, "200 OK", "application/json", b, (size_t)k); return;
    }
    if (!strncmp(path, "/__link?up=", 11)) { wiz_pico_set_link(path[11] == '1', strstr(path, "&peer=0") == NULL); reply(c, "200 OK", "text/plain", "ok", 2); return; }
    if (!strncmp(path, "/__pico_refetch", 15)) { wiz_pico_refetch(wiz_link()); reply(c, "200 OK", "text/plain", "ok", 2); return; }
    if (!strcmp(path, "/__at_started")) { char m[8]; int n = snprintf(m, sizeof(m), "%u", wiz_autotune_started_mask()); reply(c, "200 OK", "text/plain", m, (size_t)n); return; }
    if (!strncmp(path, "/__pressed?v=", 13)) { s_wiz_pressed = path[13] == 'n' ? -1 : (path[13] == '1'); if (s_wiz_pressed == 1 && !s_wiz_estop) s_wiz_seen = true; /* the board records a press only while unverified */ reply(c, "200 OK", "text/plain", "ok", 2); return; }
    if (!strncmp(path, "/__seen?v=", 10)) { s_wiz_seen = path[10] == '1'; reply(c, "200 OK", "text/plain", "ok", 2); return; }
    if (!strncmp(path, "/__estop?v=", 11)) { s_wiz_estop = path[11] == '1'; reply(c, "200 OK", "text/plain", "ok", 2); return; }
    if (!strncmp(path, "/__sync_clock", 13)) { wiz_sync_clock(); reply(c, "200 OK", "text/plain", "ok", 2); return; }
    if (!strncmp(path, "/__advance?ms=", 14)) { fake_time_advance_ms((uint32_t)atoll(path + 14)); wiz_time_advance((long long)(atoll(path + 14) / 1000)); reply(c, "200 OK", "text/plain", "ok", 2); return; }
    { static uint32_t x = 2463534242u; uint32_t v[32]; for (int i = 0; i < 32; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; v[i] = x; } fake_sysinfo_script_random_sequence(v, 32); } /* a real board's random numbers differ */
    s_resp_hdrs[0] = 0;
    char *q = strchr(path, '?');
    if (q) *q = 0;
    s_raw_hdrs = strstr(req, "\r\n") ? strstr(req, "\r\n") + 2 : "";
    if (!strncmp(meth, "GET", 3) && !strcmp(path, "/login") && serve_file(c, web, "login_page.html")) return; /* the gzip blob is empty on the host: serve the source page */
    const int m = !strcmp(meth, "POST") ? HTTP_POST : HTTP_GET;
    for (int i = 0; i < s_nroutes; i++) {
        if (s_routes[i].method != m || strcmp(s_routes[i].uri, path)) continue;
        s_out_len = 0;
        if (s_out) s_out[0] = 0;
        snprintf(s_status, sizeof(s_status), "200 OK");
        s_in = req + hdr_end; s_in_len = (size_t)(got - hdr_end); s_in_off = 0;
        httpd_req_t r; memset(&r, 0, sizeof(r));
        r.method = m; r.user_ctx = s_routes[i].ctx; r.content_len = (long long)s_in_len;
        snprintf(r.uri, sizeof(r.uri), "%s", path);
        (void)s_routes[i].fn(&r);
        char st[80];
        const char *s = s_status;
        if (s[0] >= '0' && s[0] <= '9' && !strchr(s, ' ')) snprintf(st, sizeof(st), "%s Status", s); else snprintf(st, sizeof(st), "%s", s);
        printf("%s %s -> %s  body=%.*s  reply=%.200s\n", meth, path, st, (int)(s_in_len < 400 ? s_in_len : 400), s_in, s_out ? s_out : "");
        fflush(stdout);
        reply(c, st, "application/json", s_out ? s_out : "", s_out_len);
        return;
    }
    if (m == HTTP_POST && !strcmp(path, "/api/estop/verify")) {
        /* The board's rule (estop_verification_confirm_checked): seen pressed, link up, input now not pressed. */
        if (s_wiz_estop) {
            reply(c, "200 OK", "application/json", "{\"ok\":true}", 11); /* already verified: ok, nothing written */
        } else if (s_wiz_seen && s_wiz_pressed == 0) {
            s_wiz_estop = true; s_wiz_seen = false;
            reply(c, "200 OK", "application/json", "{\"ok\":true}", 11);
        } else {
            const char *j = "{\"ok\":false,\"error\":\"The controller has not seen the emergency stop pressed and released.\"}";
            reply(c, "409 Conflict", "application/json", j, strlen(j));
        }
        return;
    }
    if (m == HTTP_GET) {
        const char *j = stub_json(path);
        if (j) { reply(c, "200 OK", "application/json", j, strlen(j)); return; }
        if (!strcmp(path, "/setup")) { if (serve_file(c, web, "setup_wizard_page.html")) return; }
        else if (path[0] == '/' && !strstr(path, "..") && serve_file(c, web, path + 1)) return;
    }
    printf("UNHOSTED %s %s\n", meth, path); fflush(stdout);
    reply(c, "404 Not Found", "application/json", "{\"error\":\"not hosted by wizdrive_host\"}", 38);
}
int main(int argc, char **argv)
{
    g_test_stub_semaphore_take_default = 1;
    if (argc < 4) return 2;
    boot(argv[1]);
    hal_kv_init_partition("wifi_nvs"); hal_kv_init_partition("nvs");
    if (argc > 4 && !strncmp(argv[4], "fill", 4)) { fill_everything(atoi(argv[4] + 4), false); }
    (void)setup_progress_http_start();
    (void)settings_http_start();
    (void)readiness_http_start();
    (void)safety_cfg_store_init();
    (void)safety_cfg_http_start(wiz_link(), NULL);
    /* the real zones POST raises the safety processor's ceiling first (WIZ-A2 ruling 1: the limits step is the one place it is set) */
    zones_http_set_hw(NULL, NULL, wiz_link());
    { static const httpd_uri_t ua = {.uri = "/api/autotune/start", .method = HTTP_POST, .handler = autotune_start_post_handler}; (void)kiln_http_register(NULL, &ua); }
    { static const httpd_uri_t us = {.uri = "/api/profile_exec/start", .method = HTTP_POST, .handler = profile_exec_start_post_handler}; (void)kiln_http_register(NULL, &us); }

    { static const httpd_uri_t u = {.uri = "/api/unit_pref", .method = HTTP_POST, .handler = unit_pref_post_handler}; (void)kiln_http_register(NULL, &u); }
    (void)security_backend_web_auth_start(); (void)security_http_start(); (void)web_auth_login_http_start(); (void)auth_totp_http_start(); (void)web_auth_session_status_http_start();
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
    SOCKET l = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a; memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET; a.sin_port = htons((u_short)atoi(argv[2])); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); /* 127.0.0.1 only */
    int one = 1; setsockopt(l, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof(one));
    if (bind(l, (struct sockaddr *)&a, sizeof(a)) || listen(l, SOMAXCONN)) { printf("bind failed\n"); return 3; }
    printf("wizdrive_host ready, %d routes\n", s_nroutes); fflush(stdout);
    /* A browser also opens spare connections it sends nothing on for a while: wait on all of them together and serve the one
     * that talks, and close gently (a hard close can drop the end of an answer). */
    SOCKET open_c[60]; int nopen = 0;
    for (;;) {
        fd_set rd; FD_ZERO(&rd); if (nopen < 60) FD_SET(l, &rd);
        for (int i = 0; i < nopen; i++) FD_SET(open_c[i], &rd);
        if (select(0, &rd, NULL, NULL, NULL) <= 0) continue;
        for (int i = nopen - 1; i >= 0; i--) {
            if (!FD_ISSET(open_c[i], &rd)) continue;
            SOCKET c = open_c[i]; open_c[i] = open_c[--nopen];
            handle(c, argv[3]);
            shutdown(c, SD_SEND);
            DWORD ms = 200; char junk[256]; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms));
            while (recv(c, junk, sizeof(junk), 0) > 0) { }
            closesocket(c);
        }
        if (nopen < 60 && FD_ISSET(l, &rd)) { SOCKET c = accept(l, NULL, NULL); if (c != INVALID_SOCKET) open_c[nopen++] = c; }
    }
}
