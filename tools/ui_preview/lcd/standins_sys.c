#include <stdlib.h>
#include <time.h>
/* Stand-ins for the firmware layers below the UI that do not depend on the scenario (storage, network, auth, boot
 * history, crash records). Each answers with a fixed, invented value. Listed in README.md. */
#include <stdio.h>
#include <string.h>
#include "scenario.h"
#include "esp_err.h"
#include "esp_ota_ops.h"
#include "mdns.h"
#include "wifi_prov.h"
#include "web_auth_store.h"
#include "boot_history.h"
#include "crash_report.h"
#include "ct_leak_alarm.h"
#include "config_divergence.h"
#include "cfg_fs.h"
#include "pref_cfg_fs.h"
#include "cfg_save_lock.h"
#include "cfg_fs_status.h"
#include "kiln_cfg_store.h"
#include "kiln_cfg_swap.h"
#include "board_temps.h"
#include "relay_cycles.h"
#include "element_watch_state.h"
#include "safety_cfg_store.h"
#include "safety_ceiling_sync.h"
#include "watchdog_cfg.h"
#include "heat_enable.h"
#include "time_sync.h"
#include "run_state.h"
#include "ui_worker.h"
#include "auth_reset_gesture.h"
#include "lvgl_port.h"

/* ---- storage layer: no files, nothing persisted ---- */
void cfg_fs_degraded_set(const char *name, bool degraded) { (void)name; (void)degraded; }
esp_err_t cfg_fs_delete(const char *rel_path) { (void)rel_path; return ESP_OK; }
bool cfg_fs_status_item_diverged(bool file_valid, bool nvs_valid, bool content_equal) { (void)file_valid; (void)nvs_valid; (void)content_equal; return false; }
esp_err_t pref_cfg_fs_commit(const char *rel_path, const void *bytes, size_t item_size, uint32_t rev, const char *what)
{ (void)rel_path; (void)bytes; (void)item_size; (void)rev; (void)what; return ESP_OK; }
void pref_cfg_fs_load_raw(const char *rel_path, size_t item_size, pref_cfg_fs_validate_fn_t validate, void *out_bytes, uint32_t *out_rev, bool *out_valid)
{ (void)rel_path; (void)item_size; (void)validate; (void)out_bytes; if (out_rev) *out_rev = 0; if (out_valid) *out_valid = false; }
void pref_cfg_fs_load_raw_quiet(const char *rel_path, size_t item_size, pref_cfg_fs_validate_fn_t validate, void *out_bytes, uint32_t *out_rev, bool *out_valid)
{ pref_cfg_fs_load_raw(rel_path, item_size, validate, out_bytes, out_rev, out_valid); }
bool pref_cfg_fs_resolve(const char *rel_path, const void *nvs_bytes, size_t item_size, bool nvs_valid, uint32_t nvs_rev, pref_cfg_fs_validate_fn_t validate,
                         void *out_bytes, uint32_t *out_rev, bool *out_used_file)
{ (void)rel_path; (void)nvs_bytes; (void)item_size; (void)validate; (void)out_bytes; if (out_rev) *out_rev = nvs_rev; if (out_used_file) *out_used_file = false; return nvs_valid; }
bool pref_cfg_fs_rev_unknown(const char *rel_path) { (void)rel_path; return false; }
bool pref_cfg_fs_save_section_enter(void) { return true; }

bool pref_cfg_fs_reset_refuses_write(void) { return false; }

/* ---- OTA partition facts for the Diagnostics page ---- */
const esp_partition_t *esp_ota_get_running_partition(void) { return NULL; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t *partition, esp_ota_img_states_t *out_state)
{ (void)partition; if (out_state) *out_state = ESP_OTA_IMG_VALID; return ESP_OK; }

/* ---- network ---- */
esp_err_t mdns_hostname_get(char *hostname) { strcpy(hostname, "kiln-example"); return ESP_OK; }
wifi_prov_mode_t wifi_prov_get_mode(void) { return WIFI_PROV_MODE_HOME; }
wifi_prov_state_t wifi_prov_get_state(void) { return g_sc.setup_complete ? WIFI_PROV_STATE_CONNECTED : WIFI_PROV_STATE_AP_MODE; }
bool wifi_prov_is_sta_connected(void) { return g_sc.setup_complete; }
esp_err_t wifi_prov_set_mode(wifi_prov_mode_t m) { (void)m; return ESP_OK; }
const char *wifi_prov_get_saved_ssid(void) { const char *e = getenv("KILN_PREVIEW_ACTIVE_SSID"); return g_sc.setup_complete ? (e && *e ? e : "ExampleHomeWifi") : ""; }
int8_t wifi_prov_get_sta_rssi(void) { return -58; }
uint8_t wifi_prov_get_ap_client_count(void) { return g_sc.setup_complete ? 0 : 1; }
const char *wifi_prov_get_ap_ssid(void) { return "kiln-example-setup"; }
const char *wifi_prov_get_ap_password(void) { return "example-pass"; }
bool wifi_prov_get_ap_pending_teardown(void) { return false; }
esp_err_t wifi_prov_set_ap_ssid(const char *s, size_t n) { (void)s; (void)n; return ESP_OK; }
esp_err_t wifi_prov_set_ap_password(const char *s, size_t n) { (void)s; (void)n; return ESP_OK; }
esp_err_t wifi_prov_get_cached_sta_ip_netmask(char *ip, size_t ipc, char *nm, size_t nmc)
{ snprintf(ip, ipc, "192.0.2.20"); snprintf(nm, nmc, "255.255.255.0"); return ESP_OK; }
const char *wifi_prov_saved_nets_recovery_hint(void) { return ""; }
void wifi_prov_get_saved_networks_cached(wifi_prov_saved_network_t *out, size_t max_results, size_t *out_count)
{
    size_t n = 0;
    if (g_sc.setup_complete && max_results > 0) { snprintf(out[n++].ssid, sizeof(out[0].ssid), "ExampleHomeWifi"); }
    if (g_sc.setup_complete && max_results > 1) { snprintf(out[n++].ssid, sizeof(out[0].ssid), "Workshop"); }
    /* names that stress the list (AUDIT5 LOW-4): 32 wide letters, Chinese, Russian */
    if (g_sc.setup_complete && max_results > 2) { snprintf(out[n++].ssid, sizeof(out[0].ssid), "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW"); }
    if (g_sc.setup_complete && max_results > 3) { snprintf(out[n++].ssid, sizeof(out[0].ssid), "\xE4\xB8\xAD\xE6\x96\x87\xE7\xBD\x91\xE7\xBB\x9C"); }
    if (g_sc.setup_complete && max_results > 4) { snprintf(out[n++].ssid, sizeof(out[0].ssid), "\xD0\xA0\xD1\x83\xD1\x81-home"); }
    *out_count = n;
}
esp_err_t wifi_prov_scan(wifi_prov_scan_result_t *r, size_t max_results, size_t *out_count)
{
    static const char *nm[] = {"ExampleHomeWifi", "Workshop", "Neighbour-5G", "Guest", "\xE4\xB8\xAD\xE6\x96\x87\xE7\xBD\x91\xE7\xBB\x9C", "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW"};
    size_t n = max_results < 6 ? max_results : 6;
    for (size_t i = 0; i < n; i++) { snprintf(r[i].ssid, sizeof(r[i].ssid), "%s", nm[i]); r[i].rssi = (int8_t)(-50 - 8 * (int)i); r[i].secure = i != 3; }
    *out_count = n;
    return ESP_OK;
}
esp_err_t wifi_prov_add_network(const char *s, size_t sn, const char *p, size_t pn) { (void)s; (void)sn; (void)p; (void)pn; return ESP_OK; }
esp_err_t wifi_prov_forget_network(const char *s, size_t sn) { (void)s; (void)sn; return ESP_OK; }

/* ---- web/LCD login: any input is accepted and discarded unread ---- */
web_auth_load_status_t web_auth_store_load_policy(web_auth_policy_t *out)
{ if (out) { out->web_enabled = true; out->lcd_enabled = true; out->web_timeout_s = 600; out->lcd_timeout_s = 120; } return WEB_AUTH_LOAD_OK; }
bool web_auth_policy_effective_enabled(web_auth_load_status_t status, bool stored_enabled) { (void)status; return stored_enabled; }
bool web_auth_store_verify_pin(web_auth_role_t role, const char *pin) { (void)role; (void)pin; return true; }
bool web_auth_store_lcd_pin_pending(void) { return false; }
const char *web_auth_store_lcd_pin_pending_banner_text(void) { return ""; }
bool web_auth_store_policy_lost(void) { return false; }
const char *web_auth_store_policy_lost_banner_text(void) { return ""; }
bool web_auth_store_storage_reset_latched(void) { return false; }
const char *web_auth_store_storage_reset_banner_text(void) { return ""; }

/* ---- history, crash record, alarms, notices: none ---- */
const char *boot_history_reason_name(uint8_t r) { (void)r; return "Power on"; }
unsigned boot_history_recent(boot_history_entry_t out[BOOT_HISTORY_RECENT]) { (void)out; return 0; }
bool crash_report_get(crash_report_record_t *out) { (void)out; return false; }
bool crash_report_has_unacknowledged(void) { return false; }
bool crash_report_acknowledge_timeout(uint32_t t, bool *o) { (void)t; if (o) *o = false; return true; }
bool ct_leak_alarm_is_active(void) { return false; }
void config_divergence_lcd_notice(const char *reason, char *out, size_t cap) { (void)reason; if (cap) out[0] = 0; }
bool safety_ceiling_sync_is_standing_diverged(char *reason_out, size_t cap) { (void)reason_out; (void)cap; return false; }
bool watchdog_cfg_panic_disabled(void) { return false; }
kiln_cfg_swap_boot_fault_kind_t kiln_cfg_swap_get_boot_fault_kind(void) { return KILN_CFG_SWAP_BOOT_FAULT_NONE; }
bool run_state_boot_finish_short(uint8_t *weak_reason, uint8_t *weak_mask) { if (!g_sc.after_reboot || g_sc.release_reason <= 0) return false; *weak_reason = (uint8_t)g_sc.release_reason; *weak_mask = (uint8_t)g_sc.release_mask; return true; }
bool run_state_get_boot_record(run_state_record_t *out) { (void)out; return false; }
uint32_t time_sync_utc_or_zero(void) { return (uint32_t)time(NULL); } /* this computer's clock, like the web part, so "done about ..." agrees */
bool heat_enable_is_granted(void) { return !g_sc.safety_down && !g_sc.has_trip; }

/* ---- kiln settings files: one example kiln ---- */
uint8_t kiln_cfg_store_count(void) { return 1; }
int32_t kiln_cfg_store_get_active_id(void) { return 1; }
bool kiln_cfg_store_get_name(int32_t id, char *out, size_t cap) { (void)id; snprintf(out, cap, "Example kiln"); return true; }

/* ---- the Pico's stored parameters: empty cache ---- */
uint32_t safety_cfg_store_cache_generation(void) { return 1; }
size_t safety_cfg_store_param_count(void) { return 0; }
bool safety_cfg_store_get_by_index(size_t index, safety_cfg_param_t *out) { (void)index; (void)out; return false; }

/* ---- board temperatures and relay wear ---- */
void board_temps_get_live(board_temps_t *out)
{
    memset(out, 0, sizeof(*out));
    out->cpu_mhz = 240; out->esp32_valid = true; out->esp32_c = 41.5f; out->thermo_count = (size_t)g_sc.zones;
    for (int i = 0; i < 3; i++) { out->thermo_cj_valid[i] = i < g_sc.zones; out->thermo_cj_c[i] = 33.0f + (float)i; }
}
void relay_cycles_budget(uint8_t relay, relay_cycles_budget_t *out)
{ (void)relay; memset(out, 0, sizeof(*out)); out->has_budget = true; out->cycles = 36500; out->uses = 18250; out->rated = 100000; out->percent = 18.25f; out->tier = RELAY_BUDGET_TIER_NONE; }
void relay_cycles_get_type(uint8_t relay, relay_type_t *type, uint32_t *rated_override) { (void)relay; *type = RELAY_TYPE_CONTACTOR; if (rated_override) *rated_override = 0; }
relay_budget_tier_t relay_cycles_max_budget_tier(void) { return RELAY_BUDGET_TIER_NONE; }

/* AGEFW-2: the element ageing result of the example kiln (the scenario's "elements" object; none = nothing published, so the LCD shows no line). */
bool element_watch_get(ew_out_t *out)
{
    static const struct { const char *n; uint8_t s; } map[] = {
        {"measuring", EW_ST_MEASURING}, {"normal", EW_ST_NORMAL}, {"weaker", EW_ST_WEAKER}, {"stronger", EW_ST_STRONGER}, {"zone_weaker", EW_ST_ZONE_WEAKER},
        {"step", EW_ST_STEP}, {"wiring", EW_ST_WIRING}, {"no_result", EW_ST_NO_RESULT},
    };
    memset(out, 0, sizeof(*out));
    if (!g_sc.has_elements) return false;
    for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (strcmp(g_sc.el_state, map[i].n) != 0) continue;
        out->state = map[i].s; out->zone = (uint8_t)g_sc.el_zone; out->percent = (uint8_t)g_sc.el_percent;
        out->counted = (uint8_t)g_sc.el_counted; out->needed = (uint8_t)g_sc.el_needed; out->stage = (uint8_t)g_sc.el_stage; out->zones = (uint8_t)g_sc.el_zones;
        out->last_use = !strcmp(g_sc.el_use, "fault") ? EW_USE_FAULT : !strcmp(g_sc.el_use, "short") ? EW_USE_SHORT : !strcmp(g_sc.el_use, "setup") ? EW_USE_SETUP : !strcmp(g_sc.el_use, "other") ? EW_USE_OTHER : !strcmp(g_sc.el_use, "used") ? EW_USE_USED : EW_USE_NONE;
        return true;
    }
    return true; /* published, state NONE */
}

/* ---- UI worker: jobs run at once, on the caller (the original runs them on a worker task) ---- */
bool ui_worker_submit(ui_worker_fn_t fn, void *arg) { fn(arg); return true; }
bool ui_worker_submit_front(ui_worker_fn_t fn, void *arg) { fn(arg); return true; }
void pref_cfg_fs_save_section_exit(bool reserved) { (void)reserved; }
void pref_cfg_fs_lock_registry_add(void *lock) { (void)lock; }

/* ---- the physical credential-reset gesture: same state machine, but "clearing" credentials clears nothing ---- */
static auth_reset_gesture_state_t s_arg;
static bool s_arg_init;
static bool arg_clear_nothing(void) { return true; }
auth_reset_gesture_state_t *auth_reset_gesture_singleton(void)
{
    if (!s_arg_init) { auth_reset_gesture_reset(&s_arg); s_arg.clear_credentials_fn = arg_clear_nothing; s_arg_init = true; }
    return &s_arg;
}
