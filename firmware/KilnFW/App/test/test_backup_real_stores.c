// test_backup_real_stores.c -- backup round trip against the REAL stores (zones, zone normals, relay names, profiles, favourites,
// built-in hides, kiln configurations, aux outputs, relay cycles, cone offsets, preferences, rates, update source).
// Nothing of these is stubbed; only hardware, HTTP transport, interlocks and the flash worker are.
//
// Every "board" is its own process and its own settings directory, so a reboot is a real one (no RAM survives):
//   (no arguments)                    the test: fill -> export -> new board import -> compare -> reboot -> compare -> export -> compare
//   fill <dir> <seed> <json> <dump>   new board, every field non-default (seed 0 = the fixed fill, else random valid values)
//   import <dir> <in> <json> <dump>   boot, POST the file, then dump and export
//   dry <dir> <in>                    boot, dry run, print the answer
//   dump <dir> <json> <dump>          boot, dump and export
//   apply <dir> <slot name> <dump>    boot, apply a saved kiln configuration by name, dump
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <process.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <direct.h>

#include "../drivers/persist/zones_config_accessors.c" /* the ZONE_CFG_FIELDS tables: the list the comparison walks */

#include "test_common.h"
#include "aux_outputs_cfg.h"
#include "backup_http.h"
#include "backup_http_internal.h"
#include "cfg_fs.h"
#include "cooling_cfg.h"
#include "display_power_cfg.h"
#include "energy_rates_cfg.h"
#include "fake_kv.h"
#include "http_async_job.h"
#include "kiln_cfg_store.h"
#include "ota_http.h"
#include "profiles_builtin.h"
#include "profiles_favorites.h"
#include "profiles_http.h"
#include "profiles_http_internal.h"
#include "ramp_assist_cfg.h"
#include "relay_cycles.h"
#include "safety_cfg_store.h"
#include "safety_cfg_write.h"
#include "system_mode_gate.h"
#include "tc_suspect_store.h"
#include "time_sync.h"
#include "unit_pref.h"
#include "update_settings.h"
#include "witness_offsets_store.h"
#include "zones_http.h"
#include "psa/crypto.h"

int g_test_failures = 0;
int g_test_count = 0;

/* ---- transport ------------------------------------------------------------------------------------------------- */
static char *s_out;
static size_t s_out_len, s_out_cap;
static char s_status[64];
static const char *s_in;
static size_t s_in_len, s_in_off;
static const char *s_dry; /* "1" = dry run */
static void out_add(const char *b, size_t n)
{
    if (s_out_len + n + 1 > s_out_cap) {
        s_out_cap = (s_out_len + n + 1) * 2;
        s_out = realloc(s_out, s_out_cap);
    }
    memcpy(s_out + s_out_len, b, n);
    s_out_len += n;
    s_out[s_out_len] = 0;
}
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { (void)r; (void)t; return ESP_OK; }
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *f, const char *v) { (void)r; if (!strcmp(f, "X-Kiln-Partial-Write")) out_add("[PARTIAL]", 9); (void)v; return ESP_OK; }
esp_err_t httpd_resp_send(httpd_req_t *r, const char *b, long long n) { (void)r; if (b) out_add(b, n < 0 ? strlen(b) : (size_t)n); return ESP_OK; }
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *b) { return httpd_resp_send(r, b, -1); }
esp_err_t httpd_resp_send_chunk(httpd_req_t *r, const char *b, size_t n) { (void)r; if (b) out_add(b, n == (size_t)-1 ? strlen(b) : n); return ESP_OK; }
esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t e, const char *m) { snprintf(s_status, sizeof(s_status), "%d", (int)e); return httpd_resp_send(r, m, -1); }
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) { (void)r; snprintf(s_status, sizeof(s_status), "%s", s); return ESP_OK; }
int httpd_req_recv(httpd_req_t *r, char *b, size_t n)
{
    (void)r;
    size_t left = s_in_len - s_in_off;
    if (n > left) n = left;
    if (n > 1436) n = 1436;
    memcpy(b, s_in + s_in_off, n);
    s_in_off += n;
    return (int)n;
}
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *f, char *v, size_t n)
{
    (void)r;
    if (s_dry && !strcmp(f, "X-Kiln-Config-Dry-Run")) { snprintf(v, n, "%s", s_dry); return ESP_OK; }
    return ESP_ERR_NOT_FOUND;
}
esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *b, size_t n) { (void)r; (void)b; (void)n; return ESP_ERR_NOT_FOUND; }
esp_err_t httpd_query_key_value(const char *q, const char *k, char *v, size_t n) { (void)q; (void)k; (void)v; (void)n; return ESP_ERR_NOT_FOUND; }
http_async_job_start_result_t http_async_job_try_start(httpd_req_t *req, const char *name, uint32_t stack, http_async_job_fn_t fn, void *ctx)
{
    (void)name; (void)stack;
    fn(req, ctx);
    return HTTP_ASYNC_JOB_STARTED;
}
bool http_async_job_busy(void) { return false; }
esp_err_t kiln_http_register(httpd_handle_t s, const httpd_uri_t *u) { (void)s; (void)u; return ESP_OK; }
httpd_handle_t wifi_provision_http_get_server(void) { return (httpd_handle_t)1; }

/* ---- hardware, interlocks, worker ------------------------------------------------------------------------------ */
ota_interlock_result_t ota_http_check_interlocks(bool a, char *r, size_t n) { (void)a; if (r && n) r[0] = 0; return OTA_INTERLOCK_OK; }
esp_err_t ota_http_refusal_drain(httpd_req_t *r) { (void)r; return ESP_OK; }
bool ota_http_req_ack_no_safety(httpd_req_t *r) { (void)r; return false; }
esp_err_t ota_http_send_interlock_refusal(httpd_req_t *r, ota_interlock_result_t i, const char *why) { (void)i; return httpd_resp_send(r, why, -1); }
void relay_authority_heat_run_active(bool *p, bool *a) { if (p) *p = false; if (a) *a = false; }
void relay_authority_heat_run_active_manual(bool *p, bool *a) { if (p) *p = false; if (a) *a = false; }
bool relay_authority_reset_in_flight(void) { return false; }
bool relay_authority_reset_refuses_writer(void) { return false; }
bool uart_bridge_ext_is_on_flash_worker(void) { return false; }
bool uart_bridge_ext_flash_worker_started(void) { return true; }
esp_err_t uart_bridge_ext_run_on_flash_worker(void (*fn)(void *), void *arg) { fn(arg); return ESP_OK; }
esp_err_t uart_bridge_ext_run_on_flash_worker_timeout(void (*fn)(void *), void *arg, uint32_t t) { (void)t; fn(arg); return ESP_OK; }
esp_err_t uart_bridge_ext_post_witness_on_flash_worker(void (*fn)(void *)) { fn(NULL); return ESP_OK; }
esp_err_t uart_bridge_ext_post_on_flash_worker(void (*fn)(void *)) { fn(NULL); return ESP_OK; }
bool autotune_engine_az_dismiss(void) { return true; }
bool cfg_fs_mount_format_ever_started(void) { return false; }
esp_err_t firing_stats_erase(uint8_t id) { (void)id; return ESP_OK; }
bool kiln_cfg_swap_zone_edits_at_risk(void) { return false; }
esp_err_t legacy_default_nvs_erase_relay_cycles(void) { return ESP_OK; }
void MAX31856_config_default(MAX31856Config *c) { memset(c, 0, sizeof(*c)); c->tc_type = 3; }
bool profile_executor_get_active_id(uint8_t *id) { (void)id; return false; }
uint32_t profile_executor_last_run_started_unix_s(uint8_t id) { (void)id; return 0; }
esp_err_t thermo_owner_command_config_channel(uint8_t c, uint8_t t, uint8_t a, bool f, bool n) { (void)c; (void)t; (void)a; (void)f; (void)n; return ESP_OK; }
bool web_client_accepts_gzip(httpd_req_t *r) { (void)r; return true; }
esp_err_t web_send_gzip_not_acceptable(httpd_req_t *r, const char *a, const char *b) { (void)r; (void)a; (void)b; return ESP_OK; }
void web_set_asset_cache_headers(httpd_req_t *r) { (void)r; }
const char *zone_sweep_refusal_str(zone_sweep_refusal_t r) { (void)r; return ""; }
uint8_t zones_ct_mapping_warn_mask(void) { return 0; }
void zones_current_sweep_abort(void) {}
void zones_current_sweep_get_status(zone_sweep_status_t *o) { memset(o, 0, sizeof(*o)); }
zone_sweep_refusal_t zones_current_sweep_start(void) { return (zone_sweep_refusal_t)1; }
bool zones_get_safety_pico_i_normal_a(uint8_t zi, float *a) { (void)zi; (void)a; return false; }
bool zones_get_safety_pico_tc_offset_c(float *a) { (void)a; return false; }
bool zones_get_safety_pico_tc_type(uint8_t *a) { (void)a; return false; }
void zones_get_safety_wiring(zone_safety_wiring_t *o) { memset(o, 0, sizeof(*o)); }
bool safety_cfg_write_apply_pairs(SafetyLinkClass *l, const safety_cfg_post_pair_t *p, int n, bool c, char *r, size_t rn, safety_ceiling_refusal_class_t *k)
{ (void)l; (void)p; (void)n; (void)c; if (r && rn) r[0] = 0; if (k) *k = SAFETY_CEILING_REFUSAL_NONE; return true; }
bool safety_cfg_write_set_and_confirm_f32(SafetyLinkClass *l, uint16_t id, float v, char *r, size_t rn, safety_ceiling_refusal_class_t *k)
{ (void)l; (void)id; (void)v; if (r && rn) r[0] = 0; if (k) *k = SAFETY_CEILING_REFUSAL_NONE; return true; }
#ifndef RT_REAL_SAFETY_STORE
static const uint16_t k_pico_ids[] = {0x0104u, 0x0106u, 0x0204u, 0x031Au, 0x031Bu, 0x031Cu};
size_t safety_cfg_store_param_count(void) { return sizeof(k_pico_ids) / sizeof(k_pico_ids[0]); }
bool safety_cfg_store_get_by_index(size_t i, safety_cfg_param_t *o)
{
    if (i >= safety_cfg_store_param_count()) return false;
    memset(o, 0, sizeof(*o));
    o->param_id = k_pico_ids[i];
    o->name = "p";
    o->type = 1;
    return true;
}
bool safety_cfg_store_lookup(uint16_t id, uint8_t *t, const char **n)
{
    for (size_t i = 0; i < safety_cfg_store_param_count(); i++)
        if (k_pico_ids[i] == id) { if (t) *t = 1; if (n) *n = "p"; return true; }
    return false;
}
bool safety_cfg_store_has_data(void) { return true; }
bool safety_cfg_store_cache_is_stale(void) { return false; }
uint32_t safety_cfg_store_cache_generation(void) { return 1; }
bool safety_cfg_store_recent_armed_refusal(void) { return false; }
void safety_cfg_store_set_refetch_listener(void (*fn)(void)) { (void)fn; }
#endif
#define PAGE(n) const uint8_t n##_start[1] = {0}; const uint8_t n##_end[1] = {0};
PAGE(backup_page_html_gz)
PAGE(profiles_page_html_gz)
PAGE(zones_page_html_gz)
PAGE(safety_config_page_html_gz)
PAGE(tuning_recommendations_json)

/* ---- boot, the order main.c uses ------------------------------------------------------------------------------- */
static void boot(const char *dir)
{
    fake_kv_reset_all();
    hal_kv_init_partition(KILN_NVS_PARTITION);
    (void)_mkdir(dir);
    if (cfg_fs_init(dir, NULL) != ESP_OK) { printf("cfg_fs_init failed\n"); exit(9); }
    (void)relay_cycles_init();
    (void)unit_pref_start();
    (void)ramp_assist_cfg_start();
    (void)display_power_cfg_start();
    (void)cooling_cfg_start();
    (void)energy_rates_cfg_start();
    (void)time_sync_start();
    (void)update_settings_start();
    (void)profiles_builtin_start();
    (void)profiles_favorites_start();
    (void)profiles_http_start();
    (void)zones_http_start();
    (void)witness_offsets_store_start();
    (void)tc_suspect_store_start();
    (void)kiln_cfg_store_init();
    uint8_t u = 0;
    for (int z = 0; z < s_zones.cfg.thermo_count; z++) u |= s_zones.cfg.zones[z].relay_mask;
    (void)aux_outputs_cfg_start(u);
    zones_config_json_set_aux_enabled_provider(aux_outputs_cfg_enabled_mask);
}

/* ---- fill ------------------------------------------------------------------------------------------------------ */
static unsigned s_rng;
static double rnd(void) { s_rng = s_rng * 1103515245u + 12345u; return ((s_rng >> 8) & 0xFFFFFFu) / 16777216.0; }
static float s_step = 0.0f;
/* a value inside [lo, hi]: fixed fill = distinct per call, random fill = anywhere, sometimes exactly a bound */
static float R(float lo, float hi)
{
    if (s_rng == 0) {
        s_step += 0.0371f;
        if (s_step > 0.9f) s_step -= 0.83f;
        return lo + (hi - lo) * (0.07f + s_step);
    }
    double x = rnd();
    if (x < 0.05) return lo;
    if (x > 0.95) return hi;
    return (float)(lo + (hi - lo) * rnd());
}
static unsigned U(unsigned lo, unsigned hi) { return lo + (unsigned)(R(0.0f, 0.999f) * (hi - lo + 1)); }

static void fill_zones(zones_cfg_t *c, int n_zones, bool on_off_last)
{
    memset(c, 0, sizeof(*c));
    c->version = ZONES_CFG_VERSION;
    c->thermo_count = (uint8_t)n_zones;
    c->relay_count = KILN_IO_RELAY_COUNT;
    c->max_simultaneous_relays = 2;
    c->continue_on_zone_trip = 1;
    c->safety_tc_type = 3;
    c->kiln_volume_dl = 1734;
    c->pc_link_abort_silence_ms = 12345.6f;
    c->timing_profile_count = MAX31856_CHANNEL_COUNT;
    for (int t = 0; t < MAX31856_CHANNEL_COUNT; t++) {
        zone_timing_profile_t *p = &c->timing_profiles[t];
        snprintf(p->name, sizeof(p->name), "tp%d", t);
        p->guard_progress_duty_min = R(0.1f, 1.0f);
        p->guard_progress_window_s = R(1, 7200);
        p->guard_drift_hysteresis_c = R(200, 500);
        p->guard_frozen_eps_c = R(0.1f, 10);
        p->guard_cross_zone_period_s = R(1, 7200);
        p->bangbang_hysteresis_c = R(1, 500);
        p->cooling_limited_margin_c = R(1, 500);
        p->cooling_limited_hold_s = R(1, 7200);
        p->ramp_lock_band_c = R(1, 190); /* the page refuses a lock band above drift - 5; a restore lowers it */
    }
    for (int i = 0; i < MAX31856_CHANNEL_COUNT; i++) {
        zone_cfg_t *z = &c->zones[i];
        z->tc_type = 3;
        for (int g = 0; g < SRC_GROUP_COUNT; g++) z->settings_source[g] = ZONE_SETTINGS_SOURCE_CUSTOM;
        if (i >= n_zones) continue;
        const bool oo = on_off_last && i == n_zones - 1;
        snprintf(z->name, sizeof(z->name), i == 1 ? "Mid \"&\\ zone" : "Zone-%d", i + 1);
        z->cal_offset_c = R(-50, 50);
        z->pid_kp = R(0.001f, 1000);
        z->pid_ki = R(0.00001f, 1);
        z->pid_kd = R(0.1f, 1000);
        z->max_ramp_c_per_hr = R(200, 1000);
        z->sanity_rate_c_per_min = R(1, 20);
        z->max_temp_c = R(1200, 1300);
        z->min_temp_c = R(-50, 0);
        z->heater_min_on_ms = R(10000, 11000);
        z->heater_min_off_ms = R(10000, 20000);
        z->heater_window_ms = R(55000, 60000);
        z->guard_wrong_dir_window_s = R(1, 7200);
        z->guard_wrong_dir_rate_c_per_min = R(0.1f, 20);
        z->guard_off_settle_s = R(1, 7200);
        z->guard_runaway_rate_c_per_min = R(0.1f, 20);
        z->guard_runaway_margin_c = R(1, 500);
        z->guard_drift_period_s = R(1, 7200);
        z->guard_sensor_fault_debounce_ticks = R(1, 100);
        z->guard_frozen_window_s = R(1, 7200);
        z->cross_zone_max_delta_c = R(1, 1000);
        z->model_k_dc = R(100, 5000);
        z->model_tau_s = R(1, 86400);
        z->model_dead_time_s = R(1, 2000);
        z->fuzzy_strength_pct = R(1, 100);
        for (int j = 0; j < n_zones; j++) {
            if (j == i) continue;
            z->coupling_coeff[j] = R(0.1f, 100);
            z->coupling_tau_s[j] = R(1, 86400);
            z->coupling_dead_time_s[j] = R(1, 86400);
        }
        z->relay_mask = (uint8_t)(1u << i);
        z->control_mode = (uint8_t)U(1, ZONE_CONTROL_MODE_PID_FUZZY);
        z->tc_type = (uint8_t)U(0, 7);
        z->thermo_mask = (uint8_t)(1u << i);
        z->ct_mask = (uint8_t)(1u << i);
        z->timing_profile = (uint8_t)((i + 1) % MAX31856_CHANNEL_COUNT);
        z->tuning_valid = 1;
        z->tuning_method = 1;
        z->tuning_rule = (uint8_t)(1 + i);
        z->tuning_settled = 1;
        z->tuning_extrapolation_converged = 1;
        z->tuning_tau_consistent = 1;
        z->tuning_baseline_c = R(10, 30);
        z->tuning_step_ambient_c = R(10, 30);
        z->tuning_raw_rise_c = R(10, 300);
        z->tuning_rise_inf_c = R(10, 3000);
        z->tuning_seq = 40u + (unsigned)i;
        z->adaptive_tune_enabled = 1;
        z->coupling_diag_k_dc = R(1, 5000);
        z->ease_off_window_mult = R(0.1f, 10);
        z->approach_rate_cap_c_per_hr = R(1, 1000);
        z->error_band_c = R(1, 100);
        z->rate_band_c_per_s = R(0.01f, 5);
        z->relay_type = (uint8_t)(i % 3);
        z->model_source = (uint8_t)(1 + (i & 1));
        z->progress_band_c = R(0.5f, 20);
        z->zone_type = oo ? 1 : 0;
        z->failsafe_state = 1;
        z->tc_sheath_tau_s = (uint16_t)U(1, 600);
        z->hyst_c = R(0.5f, 25);
        z->min_on_s = (uint16_t)U(1, 3600);
        z->min_off_s = (uint16_t)U(1, 3600);
        z->model_fit_temp_c = R(300, 900);
        z->model_fit_ambient_c = R(5, 40);
        z->coil_power_w = R(1000, 6000);
        z->autotune_baseline_k_dc = R(100, 5000);
        z->loss_alpha = R(0.0003f, 0.001f);
        z->loss_beta = R(1e-13f, 1e-12f);
        z->loss_t_amb_c = 21.5f;
        z->loss_t_lo_c = 251.25f;
        z->loss_t_hi_c = 1101.75f;
        z->loss_source = (uint8_t)(1 + (i & 1));
    }
    if (n_zones > 1) c->zones[1].settings_source[SRC_GROUP_GUARDS] = 0;
}

static bool fill_store(int n_zones, bool on_off_last)
{
    static zones_cfg_t c;
    const char *why = "";
    int tries = 0;
    do {
        fill_zones(&c, n_zones, on_off_last);
        if (++tries > 200) { printf("no valid fill: %s\n", why); return false; }
    } while (!zones_config_json_validate(&c, &why));
    s_zones.cfg = c;
    return nvs_save() == ESP_OK;
}

static void fill_everything(int n_zones, bool on_off_last)
{
    if (!fill_store(n_zones, on_off_last)) exit(8);
    for (int z = 0; z < n_zones; z++) { zones_config_push_relay_type((uint8_t)z); (void)zone_normals_set((uint8_t)z, 11.25f + (float)z); }
    for (uint8_t r = 1; r <= 4; r++) {
        char nm[16];
        snprintf(nm, sizeof(nm), "Rly %u", r);
        TEST_CHECK(zones_config_set_relay_name(r, nm), "relay name set");
    }
    aux_output_entry_t a = {.enabled = 1, .tc_zone_plus1 = 1, .min_on_s = 77, .hyst_c = 3.25f, .min_off_s = 66};
    TEST_CHECK(aux_outputs_cfg_set(4, &a, (uint8_t)((1u << n_zones) - 1u)) == ESP_OK, "aux relay 4 set");
    relay_cycles_add(0x01, 1111);
    relay_cycles_add(0x02, 2222);
    relay_cycles_add(0x08, 4444);
    (void)relay_cycles_flush();
    TEST_CHECK(unit_pref_set((unit_pref_t)1) == ESP_OK, "unit F");
    TEST_CHECK(ramp_assist_cfg_set_all(true, 137) == ESP_OK, "ramp assist");
    TEST_CHECK(display_power_cfg_set(42, (display_timeout_setting_t)2, true, false) == ESP_OK, "display");
    TEST_CHECK(cooling_cfg_set_safe_open_dc(777) == ESP_OK, "safe open");
    TEST_CHECK(time_sync_set_tz("PST8PDT,M3.2.0,M11.1.0") == ESP_OK, "tz");
    TEST_CHECK(update_settings_set("someone/some-repo") == ESP_OK, "repo");
    energy_rates_t er;
    energy_rates_cfg_get(&er);
    er.count = 2;
    er.default_price = 4321;
    strcpy(er.currency, "EUR");
    strcpy(er.note, "TOU \"x\"");
    er.entries[0] = (energy_rate_entry_t){0x00F, 0x1F, 0, 60, 480, 1234};
    er.entries[1] = (energy_rate_entry_t){0xFF0, 0x7F, 0, 960, 1260, 6543};
    TEST_CHECK(energy_rates_cfg_set(&er) == ESP_OK, "rates");
    for (int i = 0; i < 6; i++) {
        profile_t p;
        memset(&p, 0, sizeof(p));
        snprintf(p.name, sizeof(p.name), i == 2 ? "Bisque \"%d\"" : "Glaze %d", i);
        p.zone_mask = i == 1 ? 1 : (uint8_t)((1u << (on_off_last ? n_zones - 1 : n_zones)) - 1u);
        p.segment_count = (uint8_t)(1 + (i * 5) % 12);
        for (int s = 0; s < p.segment_count; s++) {
            p.segments[s].target_c = 100.0f + 73.3f * (float)(s + i);
            p.segments[s].ramp_c_per_hr = 20.1f + 11.7f * (float)s;
            p.segments[s].dwell_min = 3u + (unsigned)s;
        }
        p.on_off_rule_count = 1;
        p.on_off_rules[0] = (profile_on_off_rule_t){.segment_index = 0, .zone_index = 11, .enable = 1, .phase_mask = 3, .direction_mask = 7,
                                                   .temp_source = 1, .temp_cmp = 1, .temp_threshold_c = 543.2f, .time_start_s = 11, .time_stop_s = 99, .invert = 1};
        uint8_t id = 0;
        char why[160];
        const uint8_t want = (uint8_t)(i * 7);
        if (!profiles_http_save(want, &p, &id, NULL, why, sizeof(why)) && !profiles_http_save(PROFILES_MAX_COUNT, &p, &id, NULL, why, sizeof(why))) {
            printf("profile %d not saved: %s\n", i, why);
            g_test_failures++;
        }
    }
    (void)profiles_favorites_set(0, true);
    (void)profiles_favorites_set(3, true);
    (void)profiles_favorites_set((uint8_t)(PROFILE_BUILTIN_ID_BASE + 1), true);
    (void)profiles_builtin_set_hidden((uint8_t)(PROFILE_BUILTIN_ID_BASE + 2), true);
    TEST_CHECK(witness_offsets_set(0, 1.75f, 3) == ESP_OK, "cone offset");
    tc_suspect_note_run_end(0, 1);
    (void)tc_suspect_flush();
    int32_t id = -1;
    char why[160] = "";
    const float keep_max = s_zones.cfg.zones[0].max_temp_c; /* Kiln A is another kiln: its zone 1 has another maximum temperature */
    s_zones.cfg.zones[0].max_temp_c = keep_max - 50.0f;
    TEST_CHECK(nvs_save() == ESP_OK, "zones of kiln A");
    if (!kiln_cfg_store_save_current("Kiln A", -1, &id, why, sizeof(why))) { printf("save A: %s\n", why); g_test_failures++; }
    (void)kiln_cfg_store_set_active_id_raw(KILN_CFG_NO_ACTIVE_ID, why, sizeof(why)); /* so that the next save does not autosave over A */
    s_zones.cfg.zones[0].max_temp_c = keep_max;
    TEST_CHECK(nvs_save() == ESP_OK, "zones of kiln B");
    if (!kiln_cfg_store_save_current("Kiln B", -1, &id, why, sizeof(why))) { printf("save B: %s\n", why); g_test_failures++; }
}

/* ---- dump: every stored value as one line ----------------------------------------------------------------------- */
static FILE *s_d;
#define P_CHARARR(o, pre, n, c) fprintf(s_d, "%s." #n "=%.*s\n", pre, (int)(c), (o)->n);
#define P_U8(o, pre, n, c) fprintf(s_d, "%s." #n "=%u\n", pre, (unsigned)(o)->n);
#define P_U16 P_U8
#define P_U32 P_U8
#define P_F32(o, pre, n, c) fprintf(s_d, "%s." #n "=%.9g\n", pre, (double)(o)->n);
#define P_U8ARR(o, pre, n, c) for (int k = 0; k < (int)(c); k++) fprintf(s_d, "%s." #n "[%d]=%u\n", pre, k, (unsigned)(o)->n[k]);
#define P_F32ARR(o, pre, n, c) for (int k = 0; k < (int)(c); k++) fprintf(s_d, "%s." #n "[%d]=%.9g\n", pre, k, (double)(o)->n[k]);
#define P_ZONEARR(o, pre, n, c)
#define P_TPARR(o, pre, n, c)
#define PZ(K, n, c) P_##K(z, pre, n, c)
#define PT(K, n, c) P_##K(t, pre, n, c)
#define PC(K, n, c) P_##K(cfg, "board", n, c)
static void dump_zones_cfg(const zones_cfg_t *cfg)
{
    char pre[24];
    ZONES_CFG_FIELDS(PC)
    for (int i = 0; i < cfg->thermo_count; i++) { /* an unused zone slot keeps factory values after a restore */
        const zone_cfg_t *z = &cfg->zones[i];
        snprintf(pre, sizeof(pre), "zone%d", i + 1);
        ZONE_CFG_FIELDS(PZ)
    }
    for (int i = 0; i < MAX31856_CHANNEL_COUNT; i++) {
        const zone_timing_profile_t *t = &cfg->timing_profiles[i];
        snprintf(pre, sizeof(pre), "timing%d", i + 1);
        ZONE_TIMING_PROFILE_FIELDS(PT)
    }
}
static void dump_all(const char *path)
{
    s_d = fopen(path, "wb");
    dump_zones_cfg(&s_zones.cfg);
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        float a = 0;
        bool m = false;
        (void)zones_config_get_normal_current(z, &a, &m);
        fprintf(s_d, "normal_current[%u]=%d %.9g\n", z, m, (double)a);
        float l = 0;
        int n = 0;
        (void)witness_offsets_get(z, &l, &n);
        fprintf(s_d, "cone_offset[%u]=%.9g n=%d\n", z, (double)l, n);
        fprintf(s_d, "tc_suspect[%u]=%u\n", z, tc_suspect_get(z));
    }
    for (uint8_t r = 1; r <= 4; r++) {
        char nm[32] = "";
        (void)zones_config_get_relay_name(r, nm, sizeof(nm));
        relay_type_t ty = 0;
        uint32_t ov = 0;
        relay_cycles_get_type((uint8_t)(r - 1), &ty, &ov);
        fprintf(s_d, "relay%u name=%s type=%d rated=%u\n", r, nm, (int)ty, (unsigned)ov);
        aux_output_entry_t a;
        if (aux_outputs_cfg_get_raw(r, &a))
            fprintf(s_d, "aux%u en=%u zone=%u hyst=%.9g on=%u off=%u\n", r, a.enabled, a.tc_zone_plus1, (double)a.hyst_c, a.min_on_s, a.min_off_s);
    }
    uint32_t cyc[RELAY_CYCLES_COUNT + 4] = {0};
    relay_cycles_get_all(cyc);
    for (int r = 0; r < RELAY_CYCLES_COUNT; r++) fprintf(s_d, "relay_cycles[%d]=%u\n", r, (unsigned)cyc[r]);
    fprintf(s_d, "unit=%d assist=%d stretch=%u bright=%u timeout=%d keep_on=%d on_error=%d\n", (int)unit_pref_get(), ramp_assist_cfg_enabled(),
            ramp_assist_cfg_stretch_max_pct(), display_power_cfg_brightness_percent(), (int)display_power_cfg_timeout_setting(),
            display_power_cfg_keep_on_while_firing(), display_power_cfg_display_on_error());
    fprintf(s_d, "safe_open=%d\n", cooling_cfg_safe_open_dc()); /* own line: a backup older than this setting does not carry it */
    time_sync_status_t ts;
    memset(&ts, 0, sizeof(ts));
    time_sync_get_status(&ts);
    fprintf(s_d, "tz=%s repo=%s\n", ts.tz, update_settings_repo());
    energy_rates_t er;
    energy_rates_cfg_get(&er);
    fprintf(s_d, "rates n=%u def=%u cur=%s note=%s\n", er.count, er.default_price, er.currency, er.note);
    for (int i = 0; i < er.count; i++)
        fprintf(s_d, "rate%d=%u %u %u %u %u\n", i, er.entries[i].months, er.entries[i].days, er.entries[i].start_min, er.entries[i].end_min, er.entries[i].price);
    for (unsigned id = 0; id < PROFILES_MAX_COUNT; id++) {
        profile_t p;
        if (!profiles_slot_used((uint8_t)id) || !profiles_http_get((uint8_t)id, &p)) continue;
        fprintf(s_d, "profile%u name=%s mask=%u segs=%u rules=%u trim=%.9g,%.9g,%.9g@%u\n", id, p.name, p.zone_mask, p.segment_count, p.on_off_rule_count,
                (double)p.zone_trim_c[0], (double)p.zone_trim_c[1], (double)p.zone_trim_c[2], p.trim_seg);
        fprintf(s_d, "favourite profile%u=%d\n", id, profiles_favorites_is((uint8_t)id)); /* own line: older backups do not carry favourites */
        for (int s = 0; s < p.segment_count; s++)
            fprintf(s_d, "profile%u.seg%d=%.9g %.9g %u %u %u %u %u %u\n", id, s, (double)p.segments[s].target_c, (double)p.segments[s].ramp_c_per_hr,
                    (unsigned)p.segments[s].dwell_min, p.segments[s].seg_kind, p.segments[s].io_target, p.segments[s].io_state, p.segments[s].io_blocking,
                    p.segments[s].io_leave_on_at_end);
        for (int s = 0; s < p.on_off_rule_count; s++) {
            const profile_on_off_rule_t *r = &p.on_off_rules[s];
            fprintf(s_d, "profile%u.rule%d=%u %u %u %u %u %u %u %u %.9g %u %u %u\n", id, s, r->segment_index, r->zone_index, r->enable, r->phase_mask, r->direction_mask,
                    r->temp_source, r->temp_ref_zone, r->temp_cmp, (double)r->temp_threshold_c, r->time_start_s, r->time_stop_s, r->invert);
        }
    }
    for (size_t i = 0; i < g_builtin_profile_count; i++)
    {
        fprintf(s_d, "builtin%u hidden=%d\n", (unsigned)i, profiles_builtin_is_hidden((uint8_t)(PROFILE_BUILTIN_ID_BASE + i)));
        fprintf(s_d, "favourite builtin%u=%d\n", (unsigned)i, profiles_favorites_is((uint8_t)(PROFILE_BUILTIN_ID_BASE + i)));
    }
    kiln_cfg_summary_t rows[16];
    uint8_t n = kiln_cfg_store_list(rows, 16);
    for (uint8_t i = 0; i < n; i++) {
        uint32_t h = 0;
        (void)kiln_cfg_store_get_package_identity(rows[i].id, NULL, NULL, &h);
        fprintf(s_d, "kiln_cfg \"%s\" hash=%08x active=%d\n", rows[i].name, (unsigned)h, rows[i].is_active);
    }
    fclose(s_d);
}

static void write_file(const char *path, const char *b, size_t n) { FILE *f = fopen(path, "wb"); fwrite(b, 1, n, f); fclose(f); }
static char *read_file(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) { *n = 0; return NULL; }
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc(*n + 1);
    *n = fread(b, 1, *n, f);
    b[*n] = 0;
    fclose(f);
    return b;
}
static void do_export(const char *path)
{
    httpd_req_t r;
    memset(&r, 0, sizeof(r));
    s_out_len = 0;
    s_status[0] = 0;
    (void)backup_export_get_handler(&r);
    write_file(path, s_out, s_out_len);
}
static bool do_import(const char *path)
{
    httpd_req_t r;
    memset(&r, 0, sizeof(r));
    s_in = read_file(path, &s_in_len);
    s_in_off = 0;
    r.content_len = (long long)s_in_len;
    s_out_len = 0;
    s_status[0] = 0;
    clock_t t0 = clock();
    (void)backup_import_post_handler(&r);
    printf("IMPORT %u bytes, %ld ms, status %s: %s\n", (unsigned)s_in_len, (long)(clock() - t0), s_status[0] ? s_status : "200", s_out_len ? s_out : "");
    return s_status[0] == 0;
}

/* lines of a that are not in b at the same place; `skip` = substrings that may differ */
static int compare_text(const char *what, const char *fa, const char *fb, const char *const *skip)
{
    size_t na, nb;
    char *a = read_file(fa, &na), *b = read_file(fb, &nb);
    int bad = 0;
    char *ca = a, *cb = b;
    while (ca && cb && (*ca || *cb)) {
        char *ea = strchr(ca, '\n'), *eb = strchr(cb, '\n');
        if (ea) *ea = 0;
        if (eb) *eb = 0;
        if (strcmp(ca, cb) != 0) {
            bool ok = false;
            for (int k = 0; skip && skip[k]; k++) ok = ok || strstr(ca, skip[k]) != NULL;
            if (!ok) { printf("  %s: before '%s' after '%s'\n", what, ca, cb); bad++; }
        }
        ca = ea ? ea + 1 : ca + strlen(ca);
        cb = eb ? eb + 1 : cb + strlen(cb);
    }
    return bad;
}

static int run(const char *self, const char *fmt, ...)
{
    char args[512], cmd[1200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(args, sizeof(args), fmt, ap);
    va_end(ap);
    snprintf(cmd, sizeof(cmd), "\"\"%s\" %s\"", self, args);
    fflush(stdout);
    return system(cmd);
}

/* The test works in its own scratch folder (the boards, files and dumps of every step), removed at the end. */
static void enter_scratch_dir(char *dir, size_t cap)
{
    const char *t = getenv("TEMP");
    snprintf(dir, cap, "%s\\kilnctl_rs_%d", t != NULL ? t : ".", (int)_getpid());
    (void)system("echo off");
    char cmd[400];
    snprintf(cmd, sizeof(cmd), "rmdir /s /q \"%s\" 2>nul", dir);
    (void)system(cmd);
    (void)_mkdir(dir);
    if (_chdir(dir) != 0) { printf("cannot enter %s\n", dir); exit(9); }
}

/* The dump line of a kiln configuration: 1 = it is the active one, 0 = it is not, -1 = no such configuration. */
static int row_active(const char *txt, const char *name)
{
    char key[80];
    snprintf(key, sizeof(key), "kiln_cfg \"%s\" hash=", name);
    const char *p = txt != NULL ? strstr(txt, key) : NULL;
    if (p == NULL) return -1;
    const char *a = strstr(p, "active=");
    return a != NULL ? (a[7] == '1') : -1;
}
static int count_active(const char *txt)
{
    int n = 0;
    for (const char *p = txt; p != NULL && (p = strstr(p, "active=1")) != NULL; p++) n++;
    return n;
}
/* A copy of the file with every `from` replaced by `to`. */
static char *replace_all_text(const char *src, const char *from, const char *to)
{
    size_t fl = strlen(from), tl = strlen(to), cnt = 0;
    for (const char *p = src; (p = strstr(p, from)) != NULL; p += fl) cnt++;
    char *out = (char *)malloc(strlen(src) + cnt * (tl > fl ? tl - fl : 0) + 1), *o = out;
    const char *p = src, *q;
    while ((q = strstr(p, from)) != NULL) { memcpy(o, p, (size_t)(q - p)); o += q - p; memcpy(o, to, tl); o += tl; p = q + fl; }
    strcpy(o, p);
    return out;
}

static int self_test(const char *self_arg)
{
    char self[400];
    if (_fullpath(self, self_arg, sizeof(self)) == NULL) snprintf(self, sizeof(self), "%s", self_arg);
    char scratch[400];
    enter_scratch_dir(scratch, sizeof(scratch));
    /* values a restore does not carry: the per-zone write counter (the restore bumps it), which saved configuration is active, and the retired ESP mirror of the safety processor's thermocouple type */
    static const char *const k_skip[] = {"tuning_seq", "kiln_cfg ", "safety_tc_type", NULL};
    for (int seed = 0; seed < 12; seed++) {
        (void)system("rmdir /s /q rt_a rt_b 2>nul");
        TEST_CHECK(run(self, "fill rt_a %d rt_1.json rt_1.txt", seed) == 0, "fill and export");
        TEST_CHECK(run(self, "import rt_b rt_1.json rt_2.json rt_2.txt") == 0, "a new board restores the file");
        TEST_CHECK(compare_text("restored", "rt_1.txt", "rt_2.txt", k_skip) == 0, "every stored value is back after the restore");
        {
            size_t n2;
            const char *t2 = read_file("rt_2.txt", &n2);
            TEST_CHECK(row_active(t2, "Kiln B") == 1 && count_active(t2) == 1, "a new board: the configuration the backup had active is active after the restore, and only it");
        }
        TEST_CHECK(run(self, "dump rt_b rt_3.json rt_3.txt") == 0, "reboot");
        TEST_CHECK(compare_text("after reboot", "rt_2.txt", "rt_3.txt", k_skip) == 0, "every restored value is still there after a reboot (the write counter and the retired mirror move once the active configuration is saved at boot)");
        { size_t n3a; TEST_CHECK(row_active(read_file("rt_3.txt", &n3a), "Kiln B") == 1, "and it is still the active configuration after a reboot"); }
        size_t n1, n3;
        char *a = read_file("rt_1.json", &n1), *b = read_file("rt_3.json", &n3);
        size_t at = 0;
        while (at < n1 && at < n3 && a[at] == b[at]) at++;
        if (n1 != n3 || at != n1) printf("  export differs at %u: ...%.80s | %.80s\n", (unsigned)at, a + (at > 20 ? at - 20 : 0), b + (at > 20 ? at - 20 : 0));
        TEST_CHECK(run(self, "apply rt_b \"Kiln B\" rt_4.txt") == 0, "the user selects the restored kiln configuration, as the answer of the restore tells");
        TEST_CHECK(compare_text("after apply", "rt_1.txt", "rt_4.txt", k_skip) == 0, "selecting the restored configuration loses nothing the backup held");
        TEST_CHECK(run(self, "retune rt_b rt_6.txt") == 0, "the active configuration is saved again, only its write counter moves");
        TEST_CHECK(run(self, "import rt_b rt_1.json rt_2.json rt_7.txt") == 0, "the same file is restored once more");
        TEST_CHECK(compare_text("write counter", "rt_4.txt", "rt_6.txt", NULL) > 0, "the write counter really moved");
        char *again = read_file("rt_7.txt", &n1);
        TEST_CHECK(strstr(again, "(2)") == NULL, "no second copy of a configuration that is already there");
        TEST_CHECK(run(self, "apply rt_b \"Kiln A\" rt_5.txt") == 0, "the user then selects the other kiln");
        char *other = read_file("rt_5.txt", &n1);
        TEST_CHECK(strstr(other, "normal_current[0]=1") == NULL && strstr(other, "cone_offset[0]=0") != NULL, "another kiln starts without the measured currents and cone offsets");
    }
    /* A board that already runs another configuration: the restored one keeps the restored values when it is selected too. */
    {
        (void)system("rmdir /s /q rt_a rt_u 2>nul");
        size_t nu;
        TEST_CHECK(run(self, "fill rt_a 0 rt_1.json rt_1.txt") == 0 && run(self, "fill rt_u 3 rt_u1.json rt_u1.txt") == 0, "the backup's board, and a board of another kiln with its own active configuration");
        TEST_CHECK(run(self, "import rt_u rt_1.json rt_u2.json rt_u2.txt") == 0, "restore onto that board");
        char before[80] = "", after[80] = "";
        const char *line = read_file("rt_u1.txt", &nu);
        if (line != NULL && (line = strstr(line, "kiln_cfg \"Kiln B\" hash=")) != NULL) snprintf(before, sizeof(before), "%.33s", line);
        line = read_file("rt_u2.txt", &nu);
        if (line != NULL && (line = strstr(line, "kiln_cfg \"Kiln B\" hash=")) != NULL) snprintf(after, sizeof(after), "%.33s", line);
        TEST_CHECK(before[0] != 0 && strcmp(before, after) == 0, "the board's own configuration is not written over with the restored zones");
        {
            const char *u2 = read_file("rt_u2.txt", &nu);
            TEST_CHECK(row_active(u2, "Kiln B (2)") == 1 && row_active(u2, "Kiln B") == 0 && count_active(u2) == 1, "a board that had another configuration active: the restored one is active now, the board's own is not");
            TEST_CHECK(u2 != NULL && strstr(u2, "normal_current[0]=1 11.25") != NULL && strstr(u2, "cone_offset[0]=1.75 n=3") != NULL, "and the restored currents and cone offsets are there without selecting anything");
        }
        TEST_CHECK(run(self, "apply rt_u \"Kiln B (2)\" rt_u3.txt") == 0, "the user selects the restored configuration");
        const char *u3 = read_file("rt_u3.txt", &nu);
        TEST_CHECK(u3 != NULL && strstr(u3, "normal_current[0]=1 11.25") != NULL && strstr(u3, "cone_offset[0]=1.75 n=3") != NULL, "the restored currents and cone offsets stay, as the answer of the restore promises");
        TEST_CHECK(run(self, "apply rt_u \"Kiln A (2)\" rt_u4.txt") == 0, "then another kiln");
        const char *u4 = read_file("rt_u4.txt", &nu);
        TEST_CHECK(u4 != NULL && strstr(u4, "normal_current[0]=1") == NULL && strstr(u4, "cone_offset[0]=0 n=0") != NULL, "a real change of the kiln clears them");
        TEST_CHECK(run(self, "fill rt_v 0 rt_v1.json rt_v1.txt") == 0 && run(self, "import rt_w rt_v1.json rt_w2.json rt_w2.txt") == 0 && run(self, "apply rt_w \"Kiln A\" rt_w3.txt") == 0, "a new board, restored, and the user selects the OTHER configuration first (nothing active)");
        const char *w3 = read_file("rt_w3.txt", &nu);
        TEST_CHECK(w3 != NULL && strstr(w3, "normal_current[0]=1") == NULL && strstr(w3, "cone_offset[0]=0 n=0") != NULL, "that is another kiln: cleared, although nothing was active");
    }
    /* Zones refused, and a file that names no active configuration: the board's own choice and its content must be as the rules say. */
    {
        size_t nf, nr;
        (void)system("rmdir /s /q rt_a rt_u rt_x rt_y 2>nul");
        TEST_CHECK(run(self, "fill rt_a 0 rt_1.json rt_1.txt") == 0 && run(self, "fill rt_u 3 rt_u1.json rt_u1.txt") == 0, "setup: the backup's board and a board with its own active configuration");
        char *good = read_file("rt_1.json", &nf);
        char *bad = replace_all_text(good, "\"zones\":[", "\"zones\":[{\"index\":99},");
        write_file("rt_bad.json", bad, strlen(bad));
        TEST_CHECK(run(self, "import rt_u rt_bad.json rt_x.json rt_x.txt") != 0, "a file whose zones are refused is refused");
        const char *x = read_file("rt_x.txt", &nr);
        const char *u1 = read_file("rt_u1.txt", &nr);
        TEST_CHECK(row_active(x, "Kiln B") == row_active(u1, "Kiln B") && count_active(x) == count_active(u1), "zones refused: the board's active configuration is unchanged");
        char hb[80] = "", ha[80] = "";
        const char *l = strstr(u1, "kiln_cfg \"Kiln B\" hash="); if (l) snprintf(hb, sizeof(hb), "%.33s", l);
        l = strstr(x, "kiln_cfg \"Kiln B\" hash="); if (l) snprintf(ha, sizeof(ha), "%.33s", l);
        TEST_CHECK(hb[0] != 0 && strcmp(hb, ha) == 0, "zones refused: and its content is unchanged");
        char *noact = replace_all_text(good, "\"is_active\":true", "\"is_active\":false");
        write_file("rt_noact.json", noact, strlen(noact));
        TEST_CHECK(run(self, "import rt_u rt_noact.json rt_y.json rt_y.txt") == 0, "a file with no active configuration restores");
        const char *y = read_file("rt_y.txt", &nr);
        TEST_CHECK(count_active(y) == 0, "a file that names no active configuration: none is active afterwards");
        l = strstr(y, "kiln_cfg \"Kiln B\" hash="); ha[0] = 0; if (l) snprintf(ha, sizeof(ha), "%.33s", l);
        TEST_CHECK(hb[0] != 0 && strcmp(hb, ha) == 0, "and the board's own configuration is not written over with the restored zones");
        free(bad);
        free(noact);
    }
    /* The backup of 5fed8ab5c (the firmware on the kiln), one zone, committed as a fixture: this version restores it onto a new board,
     * says what the file did not carry, and keeps what the old firmware wrote. Nothing in it is personal (the fill is synthetic). */
    {
        char fixture[500];
        snprintf(fixture, sizeof(fixture), "%s", __FILE__);
        char *slash = strrchr(fixture, '\\');
        char *slash2 = strrchr(fixture, '/');
        if (slash2 > slash) slash = slash2;
        snprintf(slash != NULL ? slash + 1 : fixture, sizeof(fixture) - (size_t)(slash != NULL ? slash + 1 - fixture : 0), "fixtures/backup_5fed8ab5c_one_zone.json");
        /* what the old firmware could not carry: the three board-wide settings, favourites and the safe-open duty cycle */
        static const char *const k_old_skip[] = {"tuning_seq", "kiln_cfg ", "safety_tc_type", "favourite ", "safe_open=", "max_simultaneous_relays", "continue_on_zone_trip", "pc_link_abort_silence_ms", NULL};
        (void)system("rmdir /s /q rt_f rt_g 2>nul");
        TEST_CHECK(run(self, "fill rt_f 1 rt_f1.json rt_f1.txt") == 0, "fill the expected values with this version (same synthetic fill as the old file)");
        TEST_CHECK(run(self, "import rt_g \"%s\" rt_g2.json rt_g2.txt > rt_g.out", fixture) == 0, "a new board restores the old firmware's backup");
        size_t no;
        char *answer = read_file("rt_g.out", &no);
        TEST_CHECK(answer != NULL && strstr(answer, "the file does not contain max simultaneous relays, continue on zone trip, PC link silence time") != NULL, "the answer names the three settings the old file lacked");
        TEST_CHECK(compare_text("old file restored", "rt_f1.txt", "rt_g2.txt", k_old_skip) == 0, "every value the old firmware wrote is back");
        TEST_CHECK(run(self, "apply rt_g \"Kiln B\" rt_g4.txt") == 0, "the user selects the restored configuration");
        TEST_CHECK(compare_text("old file, after apply", "rt_f1.txt", "rt_g4.txt", k_old_skip) == 0, "selecting it loses no measured current and no cone offset of the old backup");
    }
    {
        char cmd[400];
        snprintf(cmd, sizeof(cmd), "cd /d %%TEMP%% && rmdir /s /q \"%s\" 2>nul", scratch);
        (void)_chdir("..");
        (void)system(cmd);
    }
    printf("%d checks, %d failed\n", g_test_count, g_test_failures);
    return g_test_failures ? 1 : 0;
}

/* A write that fails (or the power that goes) at the n-th file write of a restore. */
static int s_write_no, s_fail_at, s_fail_kind; /* kind 0: that write fails; 1: it and every later one; 2: power loss */
static bool refuse_write(void)
{
    s_write_no++;
    if (s_fail_at == 0 || s_write_no < s_fail_at) return false;
    if (s_fail_kind == 2) { fflush(stdout); _exit(77); }
    return s_fail_kind == 1 || s_write_no == s_fail_at;
}

int main(int argc, char **argv)
{
    g_test_stub_semaphore_take_default = 1; /* pdTRUE: a real mutex is free when nobody holds it (the stub says "timeout" by default) */
    if (argc < 3) return self_test(argv[0]);
    const char *m = argv[1];
    boot(argv[2]);
    if (!strcmp(m, "fill")) {
        s_rng = (unsigned)atoi(argv[3]) * 7919u;
        const int seed = atoi(argv[3]);
        fill_everything(1 + (seed + 2) % 3, seed % 2 == 1 && (1 + (seed + 2) % 3) > 1);
        dump_all(argv[5]);
        do_export(argv[4]);
        return g_test_failures;
    }
    if (!strcmp(m, "import")) {
        bool ok = do_import(argv[3]);
        dump_all(argv[5]);
        do_export(argv[4]);
        return ok ? 0 : 1;
    }
    if (!strcmp(m, "failat")) { /* dir file n kind dump */
        s_fail_at = atoi(argv[4]);
        s_fail_kind = atoi(argv[5]);
        cfg_fs_set_write_refuse_hook(refuse_write);
        bool ok = do_import(argv[3]);
        printf("writes %d\n", s_write_no);
        dump_all(argv[6]);
        return ok ? 0 : 1;
    }
    if (!strcmp(m, "retune")) { /* dir dump: save zone 1's own tuning record again, which only moves its write counter (and autosaves the active configuration) */
        zone_tuning_quality_t q;
        bool ok = zones_config_get_tuning_quality(0, &q) && zones_config_set_tuning_quality(0, &q);
        dump_all(argv[3]);
        return ok ? 0 : 1;
    }
    if (!strcmp(m, "dry")) {
        s_dry = "1";
        return do_import(argv[3]) ? 0 : 1;
    }
    if (!strcmp(m, "dump")) {
        dump_all(argv[4]);
        do_export(argv[3]);
        return 0;
    }
    if (!strcmp(m, "apply")) {
        kiln_cfg_summary_t rows[16];
        uint8_t n = kiln_cfg_store_list(rows, 16);
        char why[256] = "";
        bool ok = false;
        for (uint8_t i = 0; i < n; i++)
            if (!strcmp(rows[i].name, argv[3])) ok = kiln_cfg_store_apply(rows[i].id, true, true, why, sizeof(why));
        if (!ok) printf("apply: %s\n", why);
        dump_all(argv[4]);
        return ok ? 0 : 1;
    }
    return 2;
}
