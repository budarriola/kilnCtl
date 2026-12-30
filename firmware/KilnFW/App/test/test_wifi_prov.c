// Host tests for App/drivers/net/wifi_prov.c's static-IP AP-fallback logic
// (TODO.md section 1's 2026-08-21 fix). No ESP-IDF/FreeRTOS runtime --
// wifi_prov.c is genuinely coupled to esp_wifi/esp_netif/esp_timer/nvs/lwIP/
// FreeRTOS, far more than any other file under host test today, so this
// pulls in a much bigger stub surface (see App/test/stubs/esp_wifi.h,
// esp_netif.h, esp_event.h, esp_timer.h, nvs.h, nvs_flash.h,
// esp_http_server.h, lwip/*, freertos/queue.h, and the freertos/task.h +
// freertos/semphr.h additions) than test_profile_feasibility.c's type-only
// stand-ins.
//
// wifi_prov.c is #included directly (not compiled as a separate source and
// linked) so this file can reach s_wifi and the do_*() statics -- the only
// way to test this module's actual behavior without a production-code seam.
// The regression under test lives entirely in do_ev_got_ip()/
// do_confirm_static_reachable()/wifi_prov_note_possible_static_reachability(),
// all static or file-scope, so there is no public API that could stand in
// for direct access. This is a HOST-TEST-ONLY convention -- wifi_prov.c
// itself is unmodified, and this file is never compiled on-target.
//
// Two things are genuinely untestable on the host and are noted, not
// silently skipped:
//   - wifi_prov_start()/owner_task() themselves (real esp_wifi/esp_netif
//     bring-up, real task creation) -- the stubs make these no-ops on
//     purpose; testing them would just be testing the stubs.
//   - The actual xQueueSend/owner_task() dispatch path -- the queue stub
//     never delivers (see freertos/queue.h), so
//     wifi_prov_note_possible_static_reachability()'s "did it decide to
//     post CMD_CONFIRM_STATIC_REACHABLE" and do_confirm_static_reachable()'s
//     "what happens once that command is serviced" are tested as two
//     separate steps rather than end-to-end through a real queue -- which
//     matches the code's own caller-thread-validates /
//     owner-task-mutates split (see wifi_prov_note_possible_static_
//     reachability()'s doc comment in wifi_prov.h).
#include "hal_time.h"
#include <stdbool.h>
#include <string.h>

#include "test_common.h"

// Needed here (ahead of wifi_prov.c's own #includes below) purely for the
// TYPES of the stub globals this file defines -- esp_wifi.h/esp_err.h/
// esp_http_server.h are otherwise only reached transitively through
// wifi_prov.c's own #include list.
#include "esp_err.h"
#include "esp_http_server.h"
#include "esp_wifi.h"
#include "lwip/sockets.h" // AF_INET6, for g_stub_getsockname_family's initializer below

// ---- Stub globals wifi_prov.c's stand-in headers read/write ----
// (extern-declared in the stub headers themselves; defined once here.)
wifi_mode_t g_stub_wifi_mode = WIFI_MODE_NULL;
int g_stub_wifi_set_mode_calls = 0;
esp_err_t g_stub_wifi_set_mode_result = ESP_OK;
// esp_wifi_set_storage()/esp_wifi_restore() counters (added 2026-09-21,
// docs/audits/wifi_factory_reset_driver_storage_2026-09-21.md) -- wifi_prov.c
// now calls esp_wifi_set_storage(RAM) once during wifi_prov_start();
// test_wifi_prov_start_sets_ram_storage() below asserts on both counters.
int g_stub_wifi_set_storage_calls = 0;
// esp_wifi_connect() counter (2026-09-25 review fix) -- proves do_add_network()/
// do_set_mode() defer the actual join to start_sta_join() (run by owner_task()
// AFTER the reply) rather than connecting synchronously inside the command body.
int g_stub_wifi_connect_calls = 0;
wifi_storage_t g_stub_wifi_last_storage = WIFI_STORAGE_FLASH;
int g_stub_wifi_restore_calls = 0;
esp_err_t g_stub_ap_info_result = ESP_OK;
int8_t g_stub_ap_info_rssi = -50;
int g_stub_getsockname_result = 0;
// 2026-09-29 review-fix round 2: widened 16 -> 48 (>= INET6_ADDRSTRLEN, 46)
// -- an IPv4-mapped AF_INET6 string like "::ffff:192.168.4.1" is 19 chars +
// NUL, which silently overran the old 16-byte buffer (MSVC's own "array
// bounds overflow" warning on the strcpy() call sites caught this).
char g_stub_local_ip[48] = "0.0.0.0";
// 2026-09-29, see stubs/lwip/sockets.h's own comment: the address family
// getsockname() reports, needed now that wifi_prov_request_arrived_on_ap()
// branches on plain AF_INET vs. IPv4-mapped AF_INET6.
int g_stub_getsockname_family = AF_INET6;
int g_stub_queue_send_calls = 0;
unsigned char g_stub_last_queue_item[256];
// esp_wifi_ap_get_sta_list()'s reported station count (2026-09-28) -- drives
// wifi_prov_get_ap_client_count(), which ap_teardown_should_defer() (wifi_prov_link.c)
// consults when web auth is off. See stubs/esp_wifi.h.
int g_stub_ap_sta_count = 0;
// esp_netif_get_ip_info()'s reported IP address (2026-09-28, see
// stubs/esp_netif.h's comment) -- controllable so sta_link_is_live()/
// reconcile_sta_state() can be tested with a station that genuinely holds a
// lease, not just "associated." Any non-zero value stands in for a real IP.
uint32_t g_stub_netif_ip_addr = 0;
uint32_t g_stub_dns_main = 0;
uint32_t g_stub_dns_backup = 0;
int g_stub_dns_set_calls = 0;
int g_stub_lwip_backup_clears = 0;
extern void fake_kv_reset_all(void);

// wifi_provision_http_start()/wifi_provision_http_get_server() are declared
// by the real wifi_provision_http.h (off-limits -- another agent owns
// wifi_provision_http.c) and called from wifi_prov_start(), which this file
// never calls. Bodies supplied here purely to satisfy the linker.
esp_err_t wifi_provision_http_start(void) { return ESP_OK; }
httpd_handle_t wifi_provision_http_get_server(void) { return NULL; }

// time_sync_notify_got_ip() is declared by the real time_sync.h and called
// from do_ev_got_ip() -- see wifi_prov.c's hook comment there. The real
// definition (time_sync.c) is off-limits to a host build (esp_netif_sntp.h/
// nvs.h, no stub written for it in this pass -- see time_sync_tz.h's header
// comment). This fake just counts calls, same "count it, don't simulate it"
// shape as g_stub_wifi_set_mode_calls above, so a test can assert the hook
// fired without needing SNTP itself to be host-testable.
int g_stub_time_sync_notify_got_ip_calls = 0;
void time_sync_notify_got_ip(void) { g_stub_time_sync_notify_got_ip_calls++; }

// http_auth_policy_web_enabled()/http_auth_any_ap_session_active() are
// declared by the real http_auth_policy_iface.h/http_session_iface.h
// (off-limits -- their real bodies pull in PSA crypto/hal_time/web_auth_store,
// none of which this narrow host-test build links) and called from
// wifi_prov_link.c's ap_teardown_should_defer() (2026-09-28 owner request:
// "reconnect to wifi ... when there are no users logged in to the website";
// 2026-09-29 owner follow-up: narrowed to "a session that arrived through the
// AP", not any admin session -- see ap_teardown_should_defer()'s own header
// comment). Fakes here are directly controllable (unlike
// time_sync_notify_got_ip() above, which only counts) so tests can drive
// every branch of ap_teardown_should_defer().
bool g_stub_web_auth_enabled = false;
bool http_auth_policy_web_enabled(void) { return g_stub_web_auth_enabled; }
// 2026-09-29: the production signal ap_teardown_should_defer() consults is
// the AP-scoped one (a LAN-only session must never defer by itself; see the
// header comment above).
bool g_stub_any_ap_session_active = false;
// (void)ap_station_present -- the WEB_AUTH_TIMEOUT_NEVER_S handling that
// parameter drives is exercised at the lower layer, test_http_session_iface.c's
// own tests against the real http_auth_any_ap_session_active(); this fake
// only needs to satisfy the (now two-argument) call site.
bool http_auth_any_ap_session_active(bool ap_station_present) {
    (void)ap_station_present;
    return g_stub_any_ap_session_active;
}
// Review fix (2026-09-29, round 2): restored as a *fake*, not dropped --
// the earlier version of this comment argued nothing calls
// http_auth_any_session_active() from this file's production call graph any
// more, so leaving it unfaked was fine. That made the LAN-only regression
// test below vacuous: reverting ap_teardown_should_defer() to the old,
// broader call would only produce a LINK ERROR against a host-test binary
// that no longer defines this symbol, never a real, specific test FAILURE --
// exactly the mistake the first negative-test attempt for this bug caught
// and abandoned (see this file's own history) but which the test itself
// didn't actually guard against. Restoring the fake, and setting it TRUE
// (with g_stub_any_ap_session_active FALSE and zero AP clients) in
// test_got_ip_drops_ap_for_lan_only_session_even_with_auth_on() below,
// means a revert to the old call now fails that test's own assertions
// (the old code would defer because *some* session is active) rather than
// merely failing to link -- confirmed by deliberately reverting the
// production call, rebuilding, and seeing that specific test fail (then
// restoring by hand and rebuilding clean again).
bool g_stub_any_session_active = false;
bool http_auth_any_session_active(void) { return g_stub_any_session_active; }

// stack_margin_register() is declared by the real stack_margin.h (safe to
// include -- that header is deliberately FreeRTOS-free, see its own top
// comment) but its .c is NOT host-tested (needs uxTaskGetStackHighWaterMark());
// wifi_prov_start() now calls it once at task-creation time (2026-09-28,
// registering wifi_prov_owner for stack-margin reporting). This fake just
// counts calls and records the last name/size, same "count it, don't
// simulate it" shape as time_sync_notify_got_ip() above.
#include "../drivers/common/stack_margin.h"
int g_stub_stack_margin_register_calls = 0;
char g_stub_stack_margin_register_last_name[32] = {0};
uint32_t g_stub_stack_margin_register_last_bytes = 0;
bool stack_margin_register(const char *name, void *task_handle_slot, uint32_t configured_stack_bytes)
{
    (void)task_handle_slot;
    g_stub_stack_margin_register_calls++;
    if (name) {
        strncpy(g_stub_stack_margin_register_last_name, name,
                sizeof(g_stub_stack_margin_register_last_name) - 1);
    }
    g_stub_stack_margin_register_last_bytes = configured_stack_bytes;
    return true;
}

// ---- R2-D (HOST_TEST_COVERAGE_GAPS round 2): controllable scan / netif fakes ----
// The shared stubs/esp_wifi.h and stubs/esp_netif.h scan and IP stubs always report
// zero access points and an empty dotted quad. Rather than edit those shared stubs
// (other host executables include them), the call sites inside the #included driver
// sources are redirected here with function-like macros, defined AFTER the stub
// headers and BEFORE wifi_prov.c. Defaults reproduce the old stub behaviour.
#include "esp_netif.h"
static uint16_t g_r2d_scan_n = 0;
static wifi_ap_record_t g_r2d_scan_recs[25];
static esp_err_t g_r2d_scan_start_rc = ESP_OK;
static esp_err_t g_r2d_scan_recs_rc = ESP_OK;
static int g_r2d_scan_start_calls = 0;
static uint16_t g_r2d_last_fetch_request = 0;
static uint32_t g_r2d_netmask = 0;
static void net_fill_scan(void);
static bool net_model_on(void);
static esp_err_t r2d_scan_start(const wifi_scan_config_t *cfg, int block)
{
    (void)cfg; (void)block;
    if (net_model_on()) net_fill_scan();
    g_r2d_scan_start_calls++;
    return g_r2d_scan_start_rc;
}
static esp_err_t r2d_scan_get_ap_num(uint16_t *num)
{
    if (num) *num = g_r2d_scan_n;
    return ESP_OK;
}
static esp_err_t r2d_scan_get_ap_records(uint16_t *num, wifi_ap_record_t *records)
{
    g_r2d_last_fetch_request = *num;
    if (g_r2d_scan_recs_rc != ESP_OK) return g_r2d_scan_recs_rc;
    uint16_t n = *num < g_r2d_scan_n ? *num : g_r2d_scan_n;
    for (uint16_t i = 0; i < n; i++) records[i] = g_r2d_scan_recs[i];
    *num = n;
    return ESP_OK;
}
static uint32_t rv_static_ip(void);
static esp_err_t r2d_get_ip_info(esp_netif_t *netif, esp_netif_ip_info_t *info)
{
    (void)netif;
    info->ip.addr = g_stub_netif_ip_addr ? g_stub_netif_ip_addr : rv_static_ip();
    info->netmask.addr = g_r2d_netmask;
    info->gw.addr = 0;
    return ESP_OK;
}
static char *r2d_ip4_ntoa(const esp_ip4_addr_t *addr, char *buf, uint32_t buflen)
{
    if (!buf || buflen == 0) return buf;
    if (addr->addr == 0) { buf[0] = '\0'; return buf; }
    snprintf(buf, buflen, "%u.%u.%u.%u", (unsigned)(addr->addr & 0xFFu), (unsigned)((addr->addr >> 8) & 0xFFu),
             (unsigned)((addr->addr >> 16) & 0xFFu), (unsigned)((addr->addr >> 24) & 0xFFu));
    return buf;
}
#define esp_wifi_scan_start(c, b) r2d_scan_start((c), (b))
#define esp_wifi_scan_get_ap_num(n) r2d_scan_get_ap_num(n)
#define esp_wifi_scan_get_ap_records(n, r) r2d_scan_get_ap_records((n), (r))
#define esp_netif_get_ip_info(n, i) r2d_get_ip_info((n), (i))
#define esp_ip4addr_ntoa(a, b, l) r2d_ip4_ntoa((a), (b), (l))


// ---- AUDIT5FIX-R1/R2: a stand-in for the Wi-Fi driver and the routers around it ------------------------------
// Behaves the way ESP-IDF 6.0.2 behaves (components/ paths under esp-idf v6.0.2; libnet80211.a read from its
// esp32s3 disassembly in the AUDIT5FIX review 2):
//   F1 esp_wifi_set_config() is refused with ESP_ERR_WIFI_STATE (0x3006) while the station is connecting, the scan
//      phase included (esp_wifi/include/esp_wifi.h:1025 "WiFi still connecting when invoke esp_wifi_set_config");
//      esp_wifi_connect() then returns ESP_ERR_WIFI_CONN (0x3007) and does nothing.
//   F2 esp_wifi_connect() on an associated station does nothing and returns ESP_OK (no new try, no event).
//   F3 esp_wifi_sta_get_ap_info() answers ESP_OK as soon as the station's bss is set, which happens at the start
//      of authentication: during auth, association and the 4-way handshake, before the password is proven.
//   F4 esp_netif_get_ip_info() on an interface that is down returns the stored address (esp_netif/lwip/
//      esp_netif_lwip.c:1998): with a static IP it is never 0. The interface goes up on WIFI_EVENT_STA_CONNECTED
//      (esp_wifi/src/wifi_default.c:122), after message 4/4 of the handshake, and down on STA_DISCONNECTED.
//   F5 esp_wifi_disconnect() works in every state: during the scan/connect phase it clears "connecting" and posts
//      reason 36, when connected reason 8. Neither is a refusal by the router.
//   - esp_netif_set_ip_info() on a live link posts IP_EVENT_STA_GOT_IP (the station netif sets
//     ESP_NETIF_FLAG_EVENT_IP_MODIFIED);
//   - a try ends a few seconds later with an association plus GOT_IP (a DHCP lease can come later), or a
//     DISCONNECTED event whose reason says why (wrong password: 15 4WAY_HANDSHAKE_TIMEOUT for WPA2, 202 AUTH_FAIL
//     for WPA3 or a router that refuses, 204 HANDSHAKE_TIMEOUT also for a weak signal; router away: NO_AP_FOUND; a
//     router that never answers: nothing).
// Events go through the real on_wifi_event()/on_ip_event() -> post_event() -> the (ring) queue, and a pump hands them
// to owner_dispatch() -- the same path the owner task takes on the device. Off by default (g_net.on == 0): every older
// test keeps the plain counting stubs.
#include "esp_event.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#define NET_MAX_ROUTERS 4
typedef struct {
    char ssid[33];
    char pw[65];
    bool up;
    bool hidden;     // not listed by a scan
    bool silent;     // a wrong password is only visible as a timeout (no event)
    int bad_reason;  // the reason a wrong password ends with (0: AUTH_FAIL)
    int8_t rssi;
} net_router_t;
typedef struct {
    bool on;
    net_router_t r[NET_MAX_ROUTERS];
    int nr;
    int linked;      // index of the router the station is associated with, -1 none
    bool att;        // a try is in flight
    int att_due;
    char att_ssid[33], att_pw[65];
    bool timer_armed;
    int timer_due;
    int now;         // seconds
    int connect_calls, noop_connects, disconnects;
    bool drop_next_gotip;
    int dhcp_s, ip_due;   // RV: seconds from association to the lease (0 = at once)
    int transient;        // RV: this many tries with the right password still end in HANDSHAKE_TIMEOUT (weak signal)
    int refused_cfg, busy_connects;
    bool wedged;          // R2: the driver refuses every configuration change (stays 'connecting')
    int transient_reason; // R3: the reason a lost handshake ends with (0: HANDSHAKE_TIMEOUT)
    int disc_delay_steps; // R3: the disconnect event of esp_wifi_disconnect() reaches us this many 50 ms waits late
    bool disc_pending;    // R3: such an event is on its way
    int disc_reason, disc_wait;
    int disc_tag_no;      // R3: the attempt number current when the event reached us (what post_event_arg() copies)
    int disc_delivered;
} net_model_t;
static net_model_t g_net;
static void net_post_disc(int reason);
static void net_post_gotip(void);
// RV: libnet80211: esp_wifi_set_config() is refused with ESP_ERR_WIFI_STATE from the start of a try to its end, the
// scan phase included ("sta is connecting, cannot set config"); esp_wifi_connect() then returns ESP_ERR_WIFI_CONN.
static esp_err_t net_set_config(wifi_interface_t i, wifi_config_t *c)
{
    if (g_net.on && i == WIFI_IF_STA && (g_net.att || g_net.wedged)) { g_net.refused_cfg++; return 0x3006; }
    return esp_wifi_set_config(i, c);
}
static bool net_netif_up(void *n) { (void)n; return g_net.on ? g_net.linked >= 0 : true; }
static bool net_model_on(void) { return g_net.on; }
static void net_fill_scan(void)
{
    g_r2d_scan_n = 0;
    memset(g_r2d_scan_recs, 0, sizeof(g_r2d_scan_recs));
    for (int i = 0; i < g_net.nr; i++) {
        if (!g_net.r[i].up || g_net.r[i].hidden) continue;
        strncpy((char *)g_r2d_scan_recs[g_r2d_scan_n].ssid, g_net.r[i].ssid, 32);
        g_r2d_scan_recs[g_r2d_scan_n].rssi = g_net.r[i].rssi;
        g_r2d_scan_n++;
    }
}
static esp_err_t net_connect(void)
{
    g_stub_wifi_connect_calls++;
    if (!g_net.on) return ESP_OK;
    g_net.connect_calls++;
    if (g_net.att) { g_net.busy_connects++; return 0x3007; }
    if (g_net.linked >= 0) { g_net.noop_connects++; return ESP_OK; } // already connected: nothing happens, ESP_OK
    wifi_config_t *c = stub_wifi_last_sta_cfg();
    snprintf(g_net.att_ssid, sizeof(g_net.att_ssid), "%s", (const char *)c->sta.ssid);
    snprintf(g_net.att_pw, sizeof(g_net.att_pw), "%s", (const char *)c->sta.password);
    g_net.att = true;
    g_net.att_due = g_net.now + 3;
    return ESP_OK;
}
static void net_unlink(void)
{
    g_net.linked = -1;
    g_stub_ap_info_result = ESP_FAIL;
    g_stub_netif_ip_addr = 0;
}
static void net_disc_maybe_late(int reason)
{
    if (g_net.disc_delay_steps > 0) { g_net.disc_pending = true; g_net.disc_reason = reason; g_net.disc_wait = g_net.disc_delay_steps; }
    else net_post_disc(reason);
}
#include "freertos/task.h"
static void net_deliver_disc(void);
// The owner's 50 ms waits: the event loop gets its turn, a delayed disconnect event arrives when its time is up.
static void net_task_delay(TickType_t ticks)
{
    (void)ticks;
    g_stub_vtaskdelay_calls++;
    if (g_net.on && g_net.disc_pending && --g_net.disc_wait <= 0) net_deliver_disc();
}
#define vTaskDelay(t) net_task_delay((t))
static esp_err_t net_disconnect(void)
{
    if (!g_net.on) return ESP_OK;
    g_net.disconnects++;
    if (g_net.att) { g_net.att = false; net_unlink(); net_disc_maybe_late(36); return ESP_OK; } // STA_LEAVING, _do_wifi_disconnect
    if (g_net.linked >= 0) { net_unlink(); net_disc_maybe_late(WIFI_REASON_ASSOC_LEAVE); }
    return ESP_OK;
}
static esp_err_t net_set_ip_info(esp_netif_t *n, const esp_netif_ip_info_t *i)
{
    esp_err_t rc = esp_netif_set_ip_info(n, i); // the plain stub (macro not defined yet at this point)
    if (g_net.on && g_net.linked >= 0) net_post_gotip();
    return rc;
}
static esp_err_t net_timer_start_once(esp_timer_handle_t t, uint64_t us)
{
    esp_err_t rc = esp_timer_start_once(t, us);
    if (!g_net.on) return rc;
    if (g_net.timer_armed) return ESP_ERR_INVALID_STATE;
    g_net.timer_armed = true;
    g_net.timer_due = g_net.now + (int)(us / 1000000u);
    return ESP_OK;
}
static esp_err_t net_timer_stop(esp_timer_handle_t t)
{
    esp_err_t rc = esp_timer_stop(t);
    if (g_net.on) g_net.timer_armed = false;
    return rc;
}
#define esp_wifi_set_config(i, c) net_set_config((i), (c))
#define esp_netif_is_netif_up(n) net_netif_up((n))
#define esp_wifi_connect() net_connect()
#define esp_wifi_disconnect() net_disconnect()
#define esp_netif_set_ip_info(n, i) net_set_ip_info((n), (i))
#define esp_timer_start_once(t, us) net_timer_start_once((t), (us))
#define esp_timer_stop(t) net_timer_stop((t))

#include "../drivers/net/wifi_prov.c"
// wifi_prov.c split 2026-09-04 (ROADMAP.md M15 A3, "files over 1500 lines
// should be broken up where it makes sense") -- the new wifi_prov_*.c pieces
// are NOT added as separate compile units in build_host_tests.ps1; this file
// #includes all of them directly, same convention as
// test_profile_executor_prestart.c's own multi-#include block, so this file
// keeps reaching every split-out module's `static`/file-scope internals
// (do_ev_got_ip()/do_confirm_static_reachable() among them) the same way it
// did when this was all one translation unit.
#include "../drivers/net/wifi_prov_nvs.c"
#include "../drivers/net/wifi_prov_link.c"
#include "../drivers/net/wifi_prov_api.c"
#include "../drivers/persist/legacy_default_nvs.h"

// Ring-mode backing storage for stubs/freertos/queue.h (see that file's
// 2026-08-24 comments) -- defined here, after the includes above, because
// TEST_STUB_QUEUE_RING_MAX_CAPACITY is only visible once freertos/queue.h has
// been pulled in transitively by wifi_prov.c's own #include chain. This file
// never enables ring mode (g_stub_queue_ring_enabled stays 0, same original
// always-pdFALSE semantics), so these definitions exist only to satisfy the
// linker now that this file builds as its own executable (2026-09-28) rather
// than sharing test_uart_log_bridge.c's definitions of the same globals.
int g_stub_queue_ring_enabled = 0;
unsigned char g_stub_queue_ring[TEST_STUB_QUEUE_RING_MAX_CAPACITY][256];
unsigned long g_stub_queue_ring_item_len[TEST_STUB_QUEUE_RING_MAX_CAPACITY];
int g_stub_queue_ring_capacity = 0;
int g_stub_queue_ring_count = 0;
int g_stub_queue_ring_head = 0;

// ---- Test scaffolding ----------------------------------------------------

// Resets every piece of state a test below might have touched, so tests
// don't leak into each other. Mirrors a fresh boot's s_wifi (all zero) plus
// the stub globals' defaults.
static void reset_state(void)
{
    memset(&s_wifi, 0, sizeof(s_wifi));
    s_saved_nets_refused = false;
    s_wifi.sta_rssi = -127;
    // post_event()/wifi_prov_post_and_wait() both refuse (silently, by design -- see
    // wifi_prov.c's owner-task comment) when s_wifi_cmd_queue is NULL, which it is
    // until wifi_prov_start() runs (called only by
    // test_wifi_prov_start_sets_ram_storage()). Point it
    // at any non-NULL value so post_event() actually reaches xQueueSend(),
    // which is what g_stub_queue_send_calls counts -- the queue is never
    // really drained (xQueueSend always "fails" in the stub, see
    // freertos/queue.h), only whether wifi_prov.c DECIDED to post matters
    // here.
    s_wifi_cmd_queue = (QueueHandle_t)1;
    g_stub_wifi_mode = WIFI_MODE_APSTA; // "AP is up alongside the join" -- the pre-GOT_IP state
    g_stub_wifi_set_mode_calls = 0;
    g_stub_ap_info_result = ESP_OK;
    g_stub_ap_info_rssi = -50;
    g_stub_getsockname_result = 0;
    strcpy(g_stub_local_ip, "0.0.0.0");
    g_stub_queue_send_calls = 0;
    g_stub_wifi_set_storage_calls = 0;
    g_stub_wifi_last_storage = WIFI_STORAGE_FLASH;
    // 2026-09-28 ap_pending_teardown additions -- default to "nobody logged
    // in, no AP client", i.e. teardown never deferred, matching every
    // pre-existing test above that expects an immediate teardown.
    g_stub_web_auth_enabled = false;
    g_stub_any_ap_session_active = false;
    g_stub_any_session_active = false;
    g_stub_ap_sta_count = 0;
    g_stub_dns_main = g_stub_dns_backup = 0;
    g_stub_dns_set_calls = 0;
    g_stub_lwip_backup_clears = 0;
    g_stub_netif_ip_addr = 0; // no lease by default -- sta_link_is_live() reads false unless a test opts in
    g_stub_getsockname_family = AF_INET6; // matches this board's CONFIG_LWIP_IPV6=y shape by default
}

// Old unit tests that exercise one handler in isolation start from "the driver was given these credentials": the
// record the owner task writes after set_config succeeded. (The path tests below never write it by hand.)
static void test_set_attempt(const char *ssid, const char *pw)
{
    uint16_t no = (uint16_t)(s_wifi.att.no + 1);
    snprintf(s_wifi.att.ssid, sizeof(s_wifi.att.ssid), "%s", ssid);
    snprintf(s_wifi.att.password, sizeof(s_wifi.att.password), "%s", pw);
    s_wifi.att.src = (s_wifi.pending_valid && strcmp(ssid, s_wifi.pending_ssid) == 0 &&
                      strcmp(pw, s_wifi.pending_password) == 0) ? WIFI_ATT_PENDING : WIFI_ATT_STORED;
    s_wifi.att.static_ip = (s_wifi.ip_mode == WIFI_PROV_IP_MODE_STATIC);
    s_wifi.att.no = no ? no : 1;
}

// ---- Tests -----------------------------------------------------------

static void test_static_wrong_address_keeps_ap_up(void)
{
    TEST_SECTION("do_ev_got_ip -- WRONG static IP reaches CONNECTED but AP stays up (the regression)");

    reset_state();
    // Plain AF_INET shape -- see get_local_ipv4_string()'s two branches in
    // wifi_prov_link.c. The mapped-AF_INET6 shape is covered separately by
    // test_static_reachability_v4_mapped_af_inet6_*() below.
    g_stub_getsockname_family = AF_INET;
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    s_wifi.static_ip_confirmed = false;
    s_wifi.state = WIFI_PROV_STATE_CONNECTING;

    do_ev_got_ip();

    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTED,
               "join still reaches CONNECTED even though the static config is unconfirmed");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 0,
               "esp_wifi_set_mode() must NOT be called -- the fallback AP is never torn down "
               "for an unconfirmed static join");
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_APSTA, "radio mode is untouched, still APSTA (AP present)");

    // Now simulate the operator's phone hitting the STILL-UP fallback AP
    // (its own IP, not the bad static address) -- this must NOT be mistaken
    // for reachability confirmation.
    strcpy(g_stub_local_ip, "192.168.4.1"); // the AP's own well-known IP
    wifi_prov_note_possible_static_reachability(3 /* fake fd -- getsockname() is stubbed, never really used */);
    TEST_CHECK(g_stub_queue_send_calls == 0,
               "a request landing on the AP's own IP (not the static address) must not even attempt "
               "to post CMD_CONFIRM_STATIC_REACHABLE");
    TEST_CHECK(!s_wifi.static_ip_confirmed, "still unconfirmed -- nothing has proven the static config works");
}

static void test_static_correct_address_would_confirm(void)
{
    TEST_SECTION("wifi_prov_note_possible_static_reachability -- a request on the STATIC address itself posts");

    reset_state();
    // Plain AF_INET shape here too -- see the sibling test above.
    g_stub_getsockname_family = AF_INET;
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    s_wifi.static_ip_confirmed = false;

    strcpy(g_stub_local_ip, "192.168.1.50"); // exact match
    wifi_prov_note_possible_static_reachability(3);
    TEST_CHECK(g_stub_queue_send_calls == 1,
               "a request that arrived on the configured static address does post "
               "CMD_CONFIRM_STATIC_REACHABLE");

    // Already confirmed: must not re-post (idempotent no-op, per the doc
    // comment).
    g_stub_queue_send_calls = 0;
    s_wifi.static_ip_confirmed = true;
    wifi_prov_note_possible_static_reachability(3);
    TEST_CHECK(g_stub_queue_send_calls == 0, "already-confirmed is a no-op, does not re-post");

    // DHCP mode: irrelevant, must not post either.
    g_stub_queue_send_calls = 0;
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.static_ip_confirmed = false;
    wifi_prov_note_possible_static_reachability(3);
    TEST_CHECK(g_stub_queue_send_calls == 0, "DHCP mode never posts -- nothing to confirm");

    // getsockname() failing: must not post.
    g_stub_queue_send_calls = 0;
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    g_stub_getsockname_result = -1;
    wifi_prov_note_possible_static_reachability(3);
    TEST_CHECK(g_stub_queue_send_calls == 0, "a getsockname() failure must not post either");

    // Negative fd (as e.g. a caller with no real socket might pass): must
    // not even reach getsockname().
    g_stub_queue_send_calls = 0;
    g_stub_getsockname_result = 0;
    wifi_prov_note_possible_static_reachability(-1);
    TEST_CHECK(g_stub_queue_send_calls == 0, "a negative fd is refused before any getsockname() call");
}

static void test_confirm_static_reachable_drops_ap(void)
{
    TEST_SECTION("do_confirm_static_reachable -- confirming a static join finally drops the AP");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    s_wifi.static_ip_confirmed = false;
    s_wifi.state = WIFI_PROV_STATE_CONNECTED; // do_ev_got_ip() already ran, AP was left up

    do_confirm_static_reachable();

    TEST_CHECK(s_wifi.static_ip_confirmed, "static_ip_confirmed is now true");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 1, "esp_wifi_set_mode() was called exactly once, to drop the AP");
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_STA, "radio mode is now STA-only -- the AP is torn down");

    // Idempotent: calling again must not touch the radio a second time.
    do_confirm_static_reachable();
    TEST_CHECK(g_stub_wifi_set_mode_calls == 1, "a second confirmation is a harmless no-op, no extra radio call");
}

static void test_confirm_static_reachable_state_changed_since(void)
{
    TEST_SECTION("do_confirm_static_reachable -- state moved on since GOT_IP: confirm but nothing to tear down");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    s_wifi.static_ip_confirmed = false;
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING; // link dropped again before the HTTP request arrived

    do_confirm_static_reachable();

    TEST_CHECK(s_wifi.static_ip_confirmed, "confirmation still records -- a future join won't need re-proving");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 0, "nothing to tear down: state is no longer CONNECTED");
}

static void test_dhcp_got_ip_drops_ap_immediately(void)
{
    TEST_SECTION("do_ev_got_ip -- DHCP join drops the AP on GOT_IP alone, unaffected by static_ip_confirmed");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.static_ip_confirmed = false; // irrelevant in DHCP mode
    s_wifi.state = WIFI_PROV_STATE_CONNECTING;

    do_ev_got_ip();

    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTED, "DHCP join reaches CONNECTED");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 1, "DHCP GOT_IP drops the AP immediately, same as before the fix");
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_STA, "radio mode is STA-only");
}

static void test_static_already_confirmed_got_ip_drops_ap(void)
{
    TEST_SECTION("do_ev_got_ip -- a static join that was ALREADY confirmed (re-join to the same good config) "
                 "drops the AP on GOT_IP without waiting for a new HTTP request");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    s_wifi.static_ip_confirmed = true; // proven on a previous join, e.g. after a disconnect/reconnect
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING;

    do_ev_got_ip();

    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTED, "rejoin reaches CONNECTED");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 1, "an already-confirmed static config drops the AP on GOT_IP");
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_STA, "radio mode is STA-only");
}

static void test_set_static_ip_resets_confirmation(void)
{
    TEST_SECTION("do_set_static_ip -- every (re)write resets static_ip_confirmed, never carries over a stale proof");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    s_wifi.static_ip_confirmed = true; // previously proven for THIS address

    // Re-typing the SAME address must still reset confirmation -- there is
    // no "unchanged, so skip the reset" special case in the production code,
    // and there shouldn't be: a re-submit could be the operator fixing a
    // netmask/gateway typo while leaving the IP itself alone.
    do_set_static_ip("192.168.1.50", "255.255.255.0", "192.168.1.1", NULL, NULL);
    TEST_CHECK(!s_wifi.static_ip_confirmed, "re-writing the static config resets confirmation, even to the same IP");

    s_wifi.static_ip_confirmed = true;
    do_set_static_ip("10.0.0.5", "255.255.255.0", "10.0.0.1", NULL, NULL);
    TEST_CHECK(!s_wifi.static_ip_confirmed, "writing a genuinely different static config resets confirmation");
    TEST_CHECK(strcmp(s_wifi.static_ip, "10.0.0.5") == 0, "the new address is stored");
}

static void test_set_static_ip_rejects_ap_subnet(void)
{
    TEST_SECTION("wifi_prov_set_static_ip() -- refuses an address inside the fallback AP's own 192.168.4.0/24 subnet");

    reset_state();
    s_wifi.started = true;

    esp_err_t err = wifi_prov_set_static_ip("192.168.4.1", "255.255.255.0", "192.168.4.1", NULL, NULL);
    TEST_CHECK(err == ESP_ERR_INVALID_ARG, "the AP's own address is refused");
    TEST_CHECK(s_wifi.ip_mode != WIFI_PROV_IP_MODE_STATIC, "refused request never applies");

    err = wifi_prov_set_static_ip("192.168.4.200", "255.255.255.0", "192.168.4.1", NULL, NULL);
    TEST_CHECK(err == ESP_ERR_INVALID_ARG, "any other address in the AP subnet is refused too, not just .1");

    // A genuinely different subnet must still pass validation and reach the
    // post -- this is not a blanket refusal of the STATIC feature. The stub
    // xQueueSend() always "fails" (see this file's top-of-file comment), so
    // the real owner_task() dispatch never runs here and the call times out
    // rather than returning ESP_OK; ESP_ERR_TIMEOUT (not ESP_ERR_INVALID_ARG)
    // is exactly the signal that validation was passed.
    err = wifi_prov_set_static_ip("192.168.1.50", "255.255.255.0", "192.168.1.1", NULL, NULL);
    TEST_CHECK(err == ESP_ERR_TIMEOUT, "an address outside 192.168.4.0/24 passes validation (times out on the stubbed queue, not refused)");
}

// ---- static-IP DNS fields (ROADMAP M18) ----
static void test_set_static_ip_dns_validation(void)
{
    TEST_SECTION("wifi_prov_set_static_ip() -- optional dns/dns2: malformed/0.0.0.0/orphan dns2 refused, unset or valid accepted");

    reset_state();
    s_wifi.started = true;
    const char *ip = "192.168.1.50", *nm = "255.255.255.0", *gw = "192.168.1.1";

    TEST_CHECK(wifi_prov_set_static_ip(ip, nm, gw, "not-an-ip", NULL) == ESP_ERR_INVALID_ARG, "malformed dns refused");
    TEST_CHECK(wifi_prov_set_static_ip(ip, nm, gw, "1.1.1", NULL) == ESP_ERR_INVALID_ARG, "3-octet dns refused");
    TEST_CHECK(wifi_prov_set_static_ip(ip, nm, gw, "256.1.1.1", NULL) == ESP_ERR_INVALID_ARG, "octet > 255 refused");
    TEST_CHECK(wifi_prov_set_static_ip(ip, nm, gw, "0.0.0.0", NULL) == ESP_ERR_INVALID_ARG, "0.0.0.0 dns refused");
    TEST_CHECK(wifi_prov_set_static_ip(ip, nm, gw, "1.1.1.1", "bogus") == ESP_ERR_INVALID_ARG, "malformed dns2 refused");
    TEST_CHECK(wifi_prov_set_static_ip(ip, nm, gw, NULL, "8.8.8.8") == ESP_ERR_INVALID_ARG, "dns2 without dns refused (NULL)");
    TEST_CHECK(wifi_prov_set_static_ip(ip, nm, gw, "", "8.8.8.8") == ESP_ERR_INVALID_ARG, "dns2 without dns refused (empty)");
    TEST_CHECK(g_stub_queue_send_calls == 0, "refused requests post nothing");

    TEST_CHECK(wifi_prov_set_static_ip(ip, nm, gw, NULL, NULL) == ESP_ERR_TIMEOUT, "no dns passes validation");
    TEST_CHECK(wifi_prov_set_static_ip(ip, nm, gw, "", "") == ESP_ERR_TIMEOUT, "empty dns/dns2 pass validation");
    TEST_CHECK(wifi_prov_set_static_ip(ip, nm, gw, "1.1.1.1", NULL) == ESP_ERR_TIMEOUT, "dns alone passes validation");
    TEST_CHECK(wifi_prov_set_static_ip(ip, nm, gw, "1.1.1.1", "8.8.8.8") == ESP_ERR_TIMEOUT, "dns + dns2 pass validation");
}

static void test_set_static_ip_stores_and_clears_dns(void)
{
    TEST_SECTION("do_set_static_ip/do_set_dhcp -- dns/dns2 stored, overwritten (not merged) on re-post, cleared by DHCP");

    reset_state();
    do_set_static_ip("192.168.1.50", "255.255.255.0", "192.168.1.1", "1.1.1.1", "8.8.8.8");
    TEST_CHECK(strcmp(wifi_prov_get_static_dns(), "1.1.1.1") == 0, "dns stored");
    TEST_CHECK(strcmp(wifi_prov_get_static_dns2(), "8.8.8.8") == 0, "dns2 stored");

    do_set_static_ip("192.168.1.50", "255.255.255.0", "192.168.1.1", NULL, NULL);
    TEST_CHECK(wifi_prov_get_static_dns()[0] == '\0' && wifi_prov_get_static_dns2()[0] == '\0',
               "re-posting without dns clears both");

    do_set_static_ip("192.168.1.50", "255.255.255.0", "192.168.1.1", "9.9.9.9", NULL);
    do_set_dhcp();
    TEST_CHECK(wifi_prov_get_static_dns()[0] == '\0' && wifi_prov_get_static_dns2()[0] == '\0', "DHCP clears dns/dns2");
}

static void test_dns_nvs_round_trip(void)
{
    TEST_SECTION("static_dns/static_dns2 -- NVS round trip; a board that predates the keys loads empty (no version bump)");

    reset_state();
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition(WIFI_NVS_PARTITION) == HAL_OK, "setup: init wifi_nvs partition");
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    strcpy(s_wifi.static_netmask, "255.255.255.0");
    strcpy(s_wifi.static_gateway, "192.168.1.1");
    strcpy(s_wifi.static_dns, "1.1.1.1");
    strcpy(s_wifi.static_dns2, "8.8.8.8");
    TEST_CHECK(nvs_save_ip_config() == ESP_OK, "save succeeds");

    memset(s_wifi.static_dns, 0, sizeof(s_wifi.static_dns));
    memset(s_wifi.static_dns2, 0, sizeof(s_wifi.static_dns2));
    memset(s_wifi.static_gateway, 0, sizeof(s_wifi.static_gateway));
    bool found = false;
    TEST_CHECK(wifi_prov_nvs_load_from(WIFI_NVS_PARTITION, &found) == ESP_OK, "load succeeds");
    TEST_CHECK(strcmp(s_wifi.static_dns, "1.1.1.1") == 0, "dns round-trips");
    TEST_CHECK(strcmp(s_wifi.static_dns2, "8.8.8.8") == 0, "dns2 round-trips");
    TEST_CHECK(strcmp(s_wifi.static_gateway, "192.168.1.1") == 0, "existing gateway key still round-trips beside them");

    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, WIFI_NVS_PARTITION) == HAL_OK, "open for key erase");
    hal_kv_erase_key(&h, NVS_KEY_STATIC_DNS);
    hal_kv_erase_key(&h, NVS_KEY_STATIC_DNS2);
    hal_kv_commit(&h);
    hal_kv_close(&h);
    strcpy(s_wifi.static_dns, "stale");
    strcpy(s_wifi.static_dns2, "stale");
    TEST_CHECK(wifi_prov_nvs_load_from(WIFI_NVS_PARTITION, &found) == ESP_OK, "load of a pre-feature record succeeds");
    TEST_CHECK(s_wifi.static_dns[0] == '\0' && s_wifi.static_dns2[0] == '\0', "absent keys load as empty, not stale");
    TEST_CHECK(strcmp(s_wifi.static_gateway, "192.168.1.1") == 0 && s_wifi.ip_mode == WIFI_PROV_IP_MODE_STATIC,
               "the rest of the static config is unaffected");
}

// Seeds a pre-split board: the default partition's "wifi_cfg" namespace holds a
// provisioned legacy single-network credential and a mode flag; wifi_nvs is
// empty (as it is right after a wifi factory reset erased the partition).
static void seed_legacy_default_wifi(void)
{
    reset_state();
    memset(&s_legacy_single, 0, sizeof(s_legacy_single));
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition(WIFI_NVS_PARTITION) == HAL_OK, "setup: init wifi_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default partition");
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, NULL) == HAL_OK, "setup: open legacy wifi_cfg");
    TEST_CHECK(hal_kv_set_str(&h, NVS_KEY_SSID, "oldnet") == HAL_OK, "setup: legacy ssid");
    TEST_CHECK(hal_kv_set_str(&h, NVS_KEY_PASS, "oldpass") == HAL_OK, "setup: legacy pass");
    TEST_CHECK(hal_kv_set_u8(&h, NVS_KEY_HAS_CREDS, 1) == HAL_OK, "setup: legacy has_creds");
    TEST_CHECK(hal_kv_set_u8(&h, NVS_KEY_MODE, 0) == HAL_OK, "setup: legacy mode");
    TEST_CHECK(hal_kv_commit(&h) == HAL_OK, "setup: commit");
    hal_kv_close(&h);
}

static void boot_wifi_migration(void)
{
    bool found = false;
    memset(&s_legacy_single, 0, sizeof(s_legacy_single));
    TEST_CHECK(wifi_prov_nvs_load_from(WIFI_NVS_PARTITION, &found) == ESP_OK, "boot: wifi_nvs load");
    wifi_prov_migrate_from_default_partition(found);
    nvs_load_saved_nets();
}

static void test_legacy_default_wifi_erase_keeps_board_unprovisioned(void)
{
    TEST_SECTION("wifi factory reset -- legacy default-partition wifi_cfg erase: the migration finds nothing "
                 "and the board stays unprovisioned (DEV_FIRMWARE_REVIEW_2 finding 1)");
    seed_legacy_default_wifi();
    boot_wifi_migration();
    TEST_CHECK(s_wifi.saved_nets.count == 1, "control: without the erase the old credentials are adopted");

    seed_legacy_default_wifi();
    TEST_CHECK(legacy_default_nvs_erase_wifi() == ESP_OK, "legacy wifi erase succeeds");
    boot_wifi_migration();
    TEST_CHECK(s_wifi.saved_nets.count == 0, "after the erase no saved network comes back");
    TEST_CHECK(!s_legacy_single.has, "after the erase no legacy single credential is found");
    s_wifi.state = WIFI_PROV_STATE_UNPROVISIONED;
    TEST_CHECK(wifi_prov_is_unprovisioned(), "board stays unprovisioned");

    /* Every key the wifi code knows must be erased: seed all of them. */
    seed_legacy_default_wifi();
    static const char *const all_keys[] = WIFI_PROV_NVS_ALL_KEYS_INIT;
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, NULL) == HAL_OK, "open");
    for (size_t i = 0; i < sizeof(all_keys) / sizeof(all_keys[0]); i++) {
        TEST_CHECK(hal_kv_set_blob(&h, all_keys[i], "x", 1) == HAL_OK, "seed every wifi key");
    }
    hal_kv_commit(&h);
    hal_kv_close(&h);
    TEST_CHECK(legacy_default_nvs_erase_wifi() == ESP_OK, "erase succeeds");
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_ONLY, NULL) == HAL_OK, "reopen");
    for (size_t i = 0; i < sizeof(all_keys) / sizeof(all_keys[0]); i++) {
        char b[4];
        size_t l = sizeof(b);
        TEST_CHECK(hal_kv_get_blob(&h, all_keys[i], b, &l) == HAL_NOT_FOUND, "every wifi key is gone");
    }
    hal_kv_close(&h);
}

// F2 (REVIEW_RECOVERY_FIX2): recovery's nvs_erase_all leaves an EMPTY wifi_cfg
// namespace in the default partition. The migration must not count it as found
// (it would adopt an all-default legacy config over the wifi_nvs AP identity).
static void test_empty_legacy_namespace_is_not_found(void)
{
    TEST_SECTION("empty default-partition wifi_cfg namespace is not 'found' (REVIEW_RECOVERY_FIX2 F2)");
    seed_legacy_default_wifi();
    bool found = false;
    TEST_CHECK(wifi_prov_nvs_load_from(NULL, &found) == ESP_OK && found, "control: a namespace holding keys is found");

    TEST_CHECK(legacy_default_nvs_erase_wifi() == ESP_OK, "erase every key; the namespace itself remains");
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_ONLY, NULL) == HAL_OK,
               "setup: the emptied namespace still opens (as after nvs_erase_all)");
    hal_kv_close(&h);
    found = true;
    TEST_CHECK(wifi_prov_nvs_load_from(NULL, &found) == ESP_OK, "load of the emptied namespace succeeds");
    TEST_CHECK(!found, "an emptied namespace is not found");

    /* End to end: a custom AP identity already in wifi_nvs survives the boot. */
    seed_legacy_default_wifi();
    TEST_CHECK(legacy_default_nvs_erase_wifi() == ESP_OK, "erase legacy keys");
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, WIFI_NVS_PARTITION) == HAL_OK, "open wifi_nvs");
    TEST_CHECK(hal_kv_set_str(&h, NVS_KEY_AP_SSID, "myap") == HAL_OK, "seed AP ssid override");
    TEST_CHECK(hal_kv_set_u8(&h, NVS_KEY_HAS_AP_SSID, 1) == HAL_OK, "seed has_ap_ssid");
    TEST_CHECK(hal_kv_commit(&h) == HAL_OK, "commit");
    hal_kv_close(&h);
    boot_wifi_migration();
    TEST_CHECK(s_wifi.has_ap_ssid_override && strcmp(s_wifi.ap_ssid, "myap") == 0,
               "AP identity override survives an emptied legacy namespace");
}

static bool legacy_wifi_key_present(const char *key)
{
    hal_kv_handle_t h;
    if (hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_ONLY, NULL) != HAL_OK) {
        return false;
    }
    bool present = hal_kv_key_exists(&h, key) == HAL_OK;
    hal_kv_close(&h);
    return present;
}

// A reboot: RAM state is lost, both NVS partitions persist.
static void simulate_reboot_state(void)
{
    reset_state();
    memset(&s_legacy_single, 0, sizeof(s_legacy_single));
}

// N1 (REVIEW_RECOVERY_FIX3): on target a typed getter returns NOT_FOUND for a key of
// another type, so a namespace holding only u8/blob keys must still count as saved
// data on the MAIN wifi_nvs load. fake_kv now models that NOT_FOUND.
static void test_main_load_keeps_ap_mode_saved_as_u8_only(void)
{
    TEST_SECTION("wifi_nvs holding only mode=AP (u8, no string keys) survives a reload "
                 "(REVIEW_RECOVERY_FIX3 N1)");
    seed_legacy_default_wifi();
    TEST_CHECK(legacy_default_nvs_erase_wifi() == ESP_OK, "legacy namespace emptied");
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, WIFI_NVS_PARTITION) == HAL_OK, "open wifi_nvs");
    TEST_CHECK(hal_kv_set_u8(&h, NVS_KEY_MODE, 1) == HAL_OK, "seed mode=AP as a u8 only");
    TEST_CHECK(hal_kv_commit(&h) == HAL_OK, "commit");
    char b[4];
    size_t l = sizeof(b);
    TEST_CHECK(hal_kv_get_str(&h, NVS_KEY_MODE, b, &l) == HAL_NOT_FOUND,
               "model check: a string read of a u8 key is NOT_FOUND, as on target");
    hal_kv_close(&h);
    simulate_reboot_state();
    bool found = false;
    TEST_CHECK(wifi_prov_nvs_load_from(WIFI_NVS_PARTITION, &found) == ESP_OK, "reload succeeds");
    TEST_CHECK(found, "a u8-only namespace counts as found");
    TEST_CHECK(s_wifi.mode == WIFI_PROV_MODE_AP, "AP mode survives the reload");
    simulate_reboot_state();
    boot_wifi_migration();
    TEST_CHECK(s_wifi.mode == WIFI_PROV_MODE_AP, "AP mode survives the full boot sequence");
}

static void test_legacy_wifi_migration_is_one_shot(void)
{
    TEST_SECTION("legacy wifi_cfg migration is one-shot: legacy keys are erased after a verified copy and "
                 "a second boot does not re-adopt (DEV_FIRMWARE_REVIEW_5 M2)");
    seed_legacy_default_wifi();
    boot_wifi_migration();
    TEST_CHECK(s_wifi.saved_nets.count == 1 && strcmp(s_wifi.saved_nets.nets[0].ssid, "oldnet") == 0,
               "first boot adopts the legacy network");
    TEST_CHECK(!legacy_wifi_key_present(NVS_KEY_SSID) && !legacy_wifi_key_present(NVS_KEY_HAS_CREDS) &&
                   !legacy_wifi_key_present(NVS_KEY_MODE),
               "legacy keys are gone after the verified migration");
    simulate_reboot_state();
    boot_wifi_migration();
    TEST_CHECK(s_wifi.saved_nets.count == 1, "second boot keeps the migrated list");
    TEST_CHECK(!s_legacy_single.has, "second boot finds no legacy credential to adopt");
}

static void test_interrupted_first_migration_retries_next_boot(void)
{
    TEST_SECTION("a first migration that dies after the mode write (wifi_nvs namespace exists, no saved_nets) "
                 "keeps the legacy credential and migrates it next boot (DEV_FIRMWARE_REVIEW_6 M1)");
    seed_legacy_default_wifi();
    /* Boot 1, interrupted: the migrate step ran (mode written, namespace created)
     * but nvs_load_saved_nets() never persisted the list (power loss / save failure). */
    bool found = false;
    memset(&s_legacy_single, 0, sizeof(s_legacy_single));
    TEST_CHECK(wifi_prov_nvs_load_from(WIFI_NVS_PARTITION, &found) == ESP_OK, "boot1: load");
    wifi_prov_migrate_from_default_partition(found);
    s_legacy_erase_pending = false;
    TEST_CHECK(legacy_wifi_key_present(NVS_KEY_SSID), "boot1: legacy ssid still present");
    simulate_reboot_state();
    /* Boot 2: wifi_nvs now has the namespace + mode key but no saved_nets record. */
    boot_wifi_migration();
    TEST_CHECK(s_wifi.saved_nets.count == 1 && strcmp(s_wifi.saved_nets.nets[0].ssid, "oldnet") == 0,
               "boot2: the legacy credential is still migrated");
    TEST_CHECK(!legacy_wifi_key_present(NVS_KEY_SSID), "boot2: legacy erased only after the verified copy");
    simulate_reboot_state();
    boot_wifi_migration();
    TEST_CHECK(s_wifi.saved_nets.count == 1, "boot3: migrated list persists");
}

extern void fake_kv_script_write_status_after(unsigned skip, hal_status_t status);
extern void fake_kv_script_silent_set_noops(unsigned count);

static bool saved_net_oldnet_persisted(void)
{
    saved_nets_blob_t rb;
    return nvs_load_saved_nets_from(WIFI_NVS_PARTITION, &rb) == ESP_OK && rb.count == 1 &&
           strcmp(rb.nets[0].ssid, "oldnet") == 0 && strcmp(rb.nets[0].password, "oldpass") == 0;
}

static void test_legacy_migration_failures_never_lose_credential(void)
{
    TEST_SECTION("legacy wifi migration with an injected write failure at every write-class call (save fail, "
                 "legacy erase fail): the credential is never lost and the next clean boot completes it "
                 "(HOST_TEST_GAP_AUDIT gap 4)");
    int kept_legacy = 0, erase_failed_but_persisted = 0;
    for (unsigned skip = 0; skip < 40; skip++) {
        seed_legacy_default_wifi();
        fake_kv_script_write_status_after(skip, HAL_NO_MEM);
        bool found = false;
        memset(&s_legacy_single, 0, sizeof(s_legacy_single));
        TEST_CHECK(wifi_prov_nvs_load_from(WIFI_NVS_PARTITION, &found) == ESP_OK, "faulted boot: load");
        wifi_prov_migrate_from_default_partition(found);
        nvs_load_saved_nets();
        bool legacy_left = legacy_wifi_key_present(NVS_KEY_SSID);
        bool persisted = saved_net_oldnet_persisted();
        TEST_CHECK(legacy_left || persisted, "credential exists in the legacy copy or the new list (never neither)");
        TEST_CHECK(s_wifi.saved_nets.count == 1 || legacy_left,
                   "RAM list holds the network unless the legacy copy still does");
        if (legacy_left) kept_legacy++;
        if (legacy_left && persisted) erase_failed_but_persisted++;
        simulate_reboot_state(); /* clears the one-shot armed fault only if it never fired; re-seed none */
        fake_kv_script_write_status_after(0, HAL_OK);
        boot_wifi_migration();
        TEST_CHECK(s_wifi.saved_nets.count == 1 && strcmp(s_wifi.saved_nets.nets[0].ssid, "oldnet") == 0,
                   "clean reboot: network present");
        TEST_CHECK(saved_net_oldnet_persisted(), "clean reboot: network persisted in the new list");
        simulate_reboot_state();
        boot_wifi_migration();
        TEST_CHECK(!legacy_wifi_key_present(NVS_KEY_SSID), "after clean boots the legacy copy is erased");
    }
    TEST_CHECK(kept_legacy > 0, "some injected failure left the legacy copy in place (failure branch reached)");
    TEST_CHECK(erase_failed_but_persisted > 0, "some injected failure hit the legacy erase after a verified copy");

    /* Lossy write: set calls silently do nothing, so the read-back must differ and keep the legacy copy. */
    for (unsigned n = 1; n < 8; n++) {
        seed_legacy_default_wifi();
        fake_kv_script_silent_set_noops(n);
        boot_wifi_migration();
        bool legacy_left = legacy_wifi_key_present(NVS_KEY_SSID);
        TEST_CHECK(legacy_left || saved_net_oldnet_persisted(), "lossy write: credential never lost");
        simulate_reboot_state();
        fake_kv_script_silent_set_noops(0);
        boot_wifi_migration();
        TEST_CHECK(saved_net_oldnet_persisted(), "lossy write: next clean boot completes the migration");
    }
}

static void test_embedded_nul_refused(void)
{
    TEST_SECTION("embedded NUL in ssid/password is refused, not truncated (audit L15)");
    TEST_CHECK(wifi_prov_add_network("ho\0x", 5, "pw", 2) == ESP_ERR_INVALID_ARG, "add: NUL in ssid refused");
    TEST_CHECK(wifi_prov_add_network("home", 4, "p\0w", 3) == ESP_ERR_INVALID_ARG, "add: NUL in password refused");
    TEST_CHECK(wifi_prov_forget_network("ho\0x", 5) == ESP_ERR_INVALID_ARG, "forget: NUL in ssid refused");
}

static void test_forget_last_network_survives_reboot(void)
{
    TEST_SECTION("forget the last saved network, then reboot: zero saved nets, legacy copy does not return");
    seed_legacy_default_wifi();
    boot_wifi_migration();
    TEST_CHECK(s_wifi.saved_nets.count == 1, "setup: migrated network present");
    TEST_CHECK(do_forget_network("oldnet") == ESP_OK, "forget succeeds");
    TEST_CHECK(s_wifi.saved_nets.count == 0, "list is empty");
    simulate_reboot_state();
    boot_wifi_migration();
    TEST_CHECK(s_wifi.saved_nets.count == 0, "after reboot there are still zero saved nets");
}

static void test_mode_and_ap_name_change_survives_reboot(void)
{
    TEST_SECTION("a mode / AP-name change made after migration survives a reboot (adopt must not revert it)");
    seed_legacy_default_wifi();
    boot_wifi_migration();
    s_wifi.mode = WIFI_PROV_MODE_AP;
    strcpy(s_wifi.ap_ssid, "MyKiln");
    s_wifi.has_ap_ssid_override = true;
    TEST_CHECK(nvs_save_mode() == ESP_OK && nvs_save_ap_ssid() == ESP_OK, "setup: persist the change");
    simulate_reboot_state();
    boot_wifi_migration();
    TEST_CHECK(s_wifi.mode == WIFI_PROV_MODE_AP, "mode change survives the reboot");
    TEST_CHECK(s_wifi.has_ap_ssid_override && strcmp(s_wifi.ap_ssid, "MyKiln") == 0,
               "AP-name change survives the reboot");
}

static void test_apply_sta_config_dns(void)
{
    TEST_SECTION("apply_sta_config -- static mode pushes DNS: dns else gateway as MAIN, dns2 else the same as MAIN for BACKUP (never 0.0.0.0)");

    reset_state();
    s_wifi.sta_netif = esp_netif_create_default_wifi_sta();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    strcpy(s_wifi.static_netmask, "255.255.255.0");
    strcpy(s_wifi.static_gateway, "192.168.1.1");
    const uint32_t gw = 192u | (168u << 8) | (1u << 16) | (1u << 24);

    g_stub_dns_main = g_stub_dns_backup = 0xDEADBEEFu;
    apply_sta_config(s_wifi.att.ssid, s_wifi.att.password);
    TEST_CHECK(g_stub_dns_main == gw, "no dns configured: MAIN follows the gateway");
    TEST_CHECK(g_stub_dns_backup == gw, "no dns2 configured: BACKUP = MAIN (esp_netif_set_dns_info refuses 0.0.0.0, so a stale backup is overwritten, not zeroed)");

    // A previously configured dns2 must not linger once dns2 is removed.
    strcpy(s_wifi.static_dns, "1.1.1.1");
    strcpy(s_wifi.static_dns2, "8.8.8.8");
    apply_sta_config(s_wifi.att.ssid, s_wifi.att.password);
    s_wifi.static_dns2[0] = '\0';
    apply_sta_config(s_wifi.att.ssid, s_wifi.att.password);
    TEST_CHECK(g_stub_dns_backup == (1u | (1u << 8) | (1u << 16) | (1u << 24)), "dns2 removed: BACKUP follows MAIN, the old 8.8.8.8 is gone");
    s_wifi.static_dns[0] = '\0';

    strcpy(s_wifi.static_dns, "1.1.1.1");
    strcpy(s_wifi.static_dns2, "8.8.8.8");
    apply_sta_config(s_wifi.att.ssid, s_wifi.att.password);
    TEST_CHECK(g_stub_dns_main == (1u | (1u << 8) | (1u << 16) | (1u << 24)), "dns configured: MAIN = dns");
    TEST_CHECK(g_stub_dns_backup == (8u | (8u << 8) | (8u << 16) | (8u << 24)), "dns2 configured: BACKUP = dns2");

    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    g_stub_dns_set_calls = 0;
    apply_sta_config(s_wifi.att.ssid, s_wifi.att.password);
    TEST_CHECK(g_stub_dns_set_calls == 0, "DHCP mode never touches DNS");

    // static -> DHCP: do_set_dhcp() must empty the lwIP BACKUP slot (a DHCP
    // lease only overwrites servers its offer includes).
    reset_state();
    s_wifi.sta_netif = esp_netif_create_default_wifi_sta();
    g_stub_dns_backup = 0xDEADBEEFu;
    do_set_dhcp();
    TEST_CHECK(g_stub_lwip_backup_clears == 1 && g_stub_dns_backup == 0, "do_set_dhcp clears the lwIP backup resolver");
}

static void test_set_dhcp_resets_confirmation(void)
{
    TEST_SECTION("do_set_dhcp -- switching back to DHCP resets static_ip_confirmed (hygiene, per the doc comment)");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    s_wifi.static_ip_confirmed = true;

    do_set_dhcp();

    TEST_CHECK(s_wifi.ip_mode == WIFI_PROV_IP_MODE_DHCP, "mode is now DHCP");
    TEST_CHECK(!s_wifi.static_ip_confirmed, "confirmation is reset -- a later switch back to STATIC starts unproven");
    TEST_CHECK(s_wifi.static_ip[0] == '\0', "the stale static IP string is cleared");
}

static void test_static_ip_confirmed_false_at_boot(void)
{
    TEST_SECTION("s_wifi.static_ip_confirmed -- false at boot (zero-initialized), same as a fresh reset_state()");

    memset(&s_wifi, 0, sizeof(s_wifi));
    TEST_CHECK(!s_wifi.static_ip_confirmed, "a zero-initialized s_wifi (boot state) has static_ip_confirmed == false");
}

static void test_wifi_prov_start_sets_ram_storage(void)
{
    TEST_SECTION("wifi_prov_start -- switches the IDF Wi-Fi driver to RAM storage "
                 "(docs/audits/wifi_factory_reset_driver_storage_2026-09-21.md) so the driver "
                 "never keeps its own flash copy of STA/AP config");

    reset_state();

    g_stub_task_create_result = pdPASS; /* owner task is now a WithCaps create (PSRAM stack) */
    esp_err_t err = wifi_prov_start();

    TEST_CHECK(err == ESP_OK, "wifi_prov_start() succeeds against the host stubs");
    TEST_CHECK(g_stub_wifi_set_storage_calls >= 1,
               "esp_wifi_set_storage() was called at least once during start-up");
    TEST_CHECK(g_stub_wifi_last_storage == WIFI_STORAGE_RAM,
               "the last esp_wifi_set_storage() call requested WIFI_STORAGE_RAM, not the flash-backed default");
}

// ---- W1 reply-slot-pool tests (docs/HTTP_POST_OWNER_MIGRATION.md) ----
// claim_reply_slot()/free_reply_slot()/abandon_or_free_reply_slot()/owner_reply() are
// static in wifi_prov.c and reached here the same way do_*() is: this file
// #includes wifi_prov.c directly. These exercise the pure claim/free/abandon/
// reply protocol against the pool's own data structures -- the freertos/
// semphr.h stub does not model real per-semaphore give/take state (see its
// header comment), so a real blocking wait can't be simulated here; what CAN
// be verified on the host, and is the actual point of this fix, is that the
// pool never writes a reply into a slot the producer has already abandoned,
// and never lets a stale generation match after a slot is recycled.
static void reset_reply_pool(void)
{
    // Reset only the protocol state -- NOT the whole struct. A blanket
    // memset would also zero .sem/.sem_storage, but ensure_reply_pool_init()
    // only creates the semaphore handles once (it's a no-op once
    // s_reply_pool_mutex is non-NULL), so a later test would inherit a NULL
    // .sem and crash the moment claim_reply_slot()'s defensive drain (or
    // owner_reply()'s xSemaphoreGive()) touched it.
    for (int i = 0; i < WIFI_REPLY_SLOT_COUNT; i++) {
        s_reply_slots[i].in_use = false;
        s_reply_slots[i].abandoned = false;
        s_reply_slots[i].replied = false;
        s_reply_slots[i].generation = 0;
        memset(&s_reply_results[i], 0, sizeof(s_reply_results[i]));
    }
}

static void test_reply_slot_normal_roundtrip(void)
{
    TEST_SECTION("reply slot pool -- normal claim -> owner_reply -> free roundtrip");
    reset_reply_pool();

    uint32_t gen = 0xFFFFFFFF;
    int slot = claim_reply_slot(&gen);
    TEST_CHECK(slot >= 0, "a free pool has a slot to claim");
    TEST_CHECK(gen == 0, "a never-used slot starts at generation 0");
    TEST_CHECK(s_reply_slots[slot].in_use, "claimed slot is marked in_use");

    wifi_result_t result;
    memset(&result, 0, sizeof(result));
    result.err = ESP_OK;
    result.scan_count = 7;
    owner_reply(slot, gen, &result);

    TEST_CHECK(s_reply_slots[slot].in_use, "owner_reply() on a live slot does not free it -- the producer does");
    TEST_CHECK(!s_reply_slots[slot].abandoned, "owner_reply() on a live slot never marks it abandoned");
    TEST_CHECK(s_reply_slots[slot].replied, "owner_reply() sets replied on a live slot");
    TEST_CHECK(s_reply_results[slot].err == ESP_OK, "the result was written into s_reply_results");
    TEST_CHECK(s_reply_results[slot].scan_count == 7, "the full result struct was written, not just err");

    // Producer's side of a successful wait: copy out, then free.
    free_reply_slot(slot);
    TEST_CHECK(!s_reply_slots[slot].in_use, "free_reply_slot() releases the slot");
    TEST_CHECK(s_reply_slots[slot].generation == gen + 1, "freeing bumps the generation");
}

static void test_reply_slot_abandon_then_owner_recycles(void)
{
    TEST_SECTION("reply slot pool -- a timed-out producer's abandon means owner_reply() recycles, never writes");
    reset_reply_pool();

    uint32_t gen;
    int slot = claim_reply_slot(&gen);
    TEST_CHECK(slot >= 0, "slot claimed");

    // Producer gives up (timeout) BEFORE the owner ever replied --
    // abandon_or_free_reply_slot() must mark abandoned, not free, since the
    // owner may still be about to act on this exact command.
    wifi_result_t late;
    memset(&late, 0, sizeof(late));
    bool got_late = abandon_or_free_reply_slot(slot, gen, &late);
    TEST_CHECK(!got_late, "no reply was pending yet -- this is a genuine timeout, not a race");
    TEST_CHECK(s_reply_slots[slot].abandoned, "abandon_or_free_reply_slot() marks the slot abandoned");
    TEST_CHECK(s_reply_slots[slot].in_use, "abandon does not free the slot itself -- the owner recycles it");
    TEST_CHECK(s_reply_slots[slot].generation == gen, "abandon does not bump the generation");

    // Owner finally gets to the command. It must recycle the slot itself and
    // must NOT write into s_reply_results or leave it claimable-but-answered.
    wifi_result_t result;
    memset(&result, 0, sizeof(result));
    result.err = ESP_ERR_TIMEOUT; // a value that must NOT end up in the slot
    owner_reply(slot, gen, &result);

    TEST_CHECK(!s_reply_slots[slot].in_use, "owner_reply() recycles an abandoned slot instead of answering it");
    TEST_CHECK(!s_reply_slots[slot].abandoned, "the recycle clears the abandoned flag too");
    TEST_CHECK(s_reply_slots[slot].generation == gen + 1,
               "recycling bumps the generation so a future claimant never inherits the abandoned state");
    TEST_CHECK(s_reply_results[slot].err != ESP_ERR_TIMEOUT,
               "owner_reply() on an abandoned slot must NOT write the result -- nobody is waiting on it");
}

// 2026-09-25 review fix: the previous version of this pool gave the
// semaphore OUTSIDE owner_reply()'s lock, which left a window where a
// producer's timeout could race in, find "not abandoned yet" (truthfully, at
// that instant) under a SEPARATE lock acquisition, and mark an
// already-replied slot abandoned forever -- a permanent leak, since nothing
// ever frees an abandoned+in_use slot again once its generation is stuck.
// This test proves the fix: owner_reply() now finishes (write + replied flag
// + give) in ONE locked operation, so a producer that reaches
// abandon_or_free_reply_slot() AFTER that finishes sees replied==true and
// takes the late-success path -- copy the result out, free the slot -- never
// the leak path.
static void test_reply_slot_timeout_races_a_completed_reply_never_leaks(void)
{
    TEST_SECTION("reply slot pool -- a timeout racing an already-completed reply frees the slot, never leaks it");
    reset_reply_pool();

    uint32_t gen;
    int slot = claim_reply_slot(&gen);
    TEST_CHECK(slot >= 0, "slot claimed");

    // Owner "wins the race": replies before the producer's timeout call runs.
    wifi_result_t result;
    memset(&result, 0, sizeof(result));
    result.err = ESP_OK;
    result.scan_count = 3;
    owner_reply(slot, gen, &result);
    TEST_CHECK(s_reply_slots[slot].replied, "owner_reply() completed and set replied before the timeout got here");

    // Producer's xSemaphoreTake() timed out anyway (its own deadline fired
    // independently of the owner's timing) and it calls the timeout path.
    wifi_result_t late;
    memset(&late, 0, sizeof(late));
    bool got_late = abandon_or_free_reply_slot(slot, gen, &late);

    TEST_CHECK(got_late, "a reply that already landed is treated as a late success, not a leak");
    TEST_CHECK(late.err == ESP_OK, "the late result was copied out correctly");
    TEST_CHECK(late.scan_count == 3, "the full late result struct was copied out, not just err");
    TEST_CHECK(!s_reply_slots[slot].in_use, "the slot is freed immediately -- no leak");
    TEST_CHECK(!s_reply_slots[slot].abandoned, "a late-success free never leaves the slot marked abandoned");
    TEST_CHECK(!s_reply_slots[slot].replied, "the freed slot's replied flag is cleared for the next claimant");
    TEST_CHECK(s_reply_slots[slot].generation == gen + 1, "freeing bumps the generation, same as any other free");

    // The freed slot must be immediately reusable -- this is the actual
    // symptom the bug produced: 6 leaked slots (this pool's whole capacity)
    // meant every subsequent Wi-Fi call refused with "reply slot pool
    // exhausted" until reboot.
    uint32_t new_gen;
    int slot2 = claim_reply_slot(&new_gen);
    TEST_CHECK(slot2 == slot, "the freed slot is claimable again, not stuck forever");
    TEST_CHECK(new_gen == gen + 1, "the reclaim sees the bumped generation");
}

static void test_reply_slot_stale_generation_never_matches_after_reuse(void)
{
    TEST_SECTION("reply slot pool -- a stale (pre-recycle) generation from owner_reply() is a fail-closed no-op");
    reset_reply_pool();

    // First claimant abandons; owner recycles it (as in the test above).
    uint32_t old_gen;
    int slot = claim_reply_slot(&old_gen);
    wifi_result_t late;
    memset(&late, 0, sizeof(late));
    abandon_or_free_reply_slot(slot, old_gen, &late);
    wifi_result_t discard;
    memset(&discard, 0, sizeof(discard));
    owner_reply(slot, old_gen, &discard); // recycles

    // A second producer claims the now-free slot -- same index, new generation.
    uint32_t new_gen;
    int slot2 = claim_reply_slot(&new_gen);
    TEST_CHECK(slot2 == slot, "the pool reuses the just-freed slot index");
    TEST_CHECK(new_gen == old_gen + 1, "the new claim gets the bumped generation, not the stale one");

    // Simulate a delayed/duplicate owner_reply() call still carrying the OLD
    // generation (should never happen given the protocol, but this is
    // exactly the fail-closed guard for if it ever did): must not touch the
    // slot the SECOND producer now owns.
    wifi_result_t stale_result;
    memset(&stale_result, 0, sizeof(stale_result));
    stale_result.err = ESP_ERR_INVALID_ARG; // a value that must NOT land on the new claimant
    owner_reply(slot, old_gen, &stale_result);

    TEST_CHECK(s_reply_slots[slot].in_use, "the second producer's live claim is untouched by a stale-generation reply");
    TEST_CHECK(s_reply_slots[slot].generation == new_gen,
               "generation is unchanged by the stale call -- it never matched");
    TEST_CHECK(s_reply_results[slot].err != ESP_ERR_INVALID_ARG,
               "the stale reply's result must never be written into the new claimant's slot");
}

// 2026-09-25 review fix: reply-before-join means a client polling
// GET /api/status right after "ok" could otherwise observe the PRE-join
// state (UNPROVISIONED/AP_MODE) and stop polling, per
// wifi_provision_page.html's poll() logic -- breaking first-time
// provisioning over the fallback AP. do_add_network() now sets
// s_wifi.state = WIFI_PROV_STATE_CONNECTING itself, on the owner task,
// before returning -- i.e. before the reply is even visible to the waiting
// producer -- and defers the actual radio join to start_sta_join(), which
// owner_task() runs only AFTER replying (out_join_after_reply).
static void test_do_add_network_sets_connecting_and_defers_the_join(void)
{
    TEST_SECTION("do_add_network() sets CONNECTING and defers the join to after the reply");
    memset(&s_wifi, 0, sizeof(s_wifi));
    g_stub_wifi_connect_calls = 0;

    bool join_after_reply = false;
    esp_err_t err = do_add_network("TestSSID", "TestPassword1", &join_after_reply);

    TEST_CHECK(err == ESP_OK, "adding a network with room in the list succeeds");
    TEST_CHECK(join_after_reply, "do_add_network() asks the owner to join AFTER it replies");
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTING,
               "state flips to CONNECTING synchronously, before the reply is visible to the producer");
    TEST_CHECK(g_stub_wifi_connect_calls == 0,
               "do_add_network() itself never calls esp_wifi_connect() -- only start_sta_join(), "
               "run later by owner_task(), does that");
}

// 2026-09-25 review fix (mirrors do_add_network() above): do_set_mode()'s
// HOME branch has the identical reply-before-join hazard -- a client polling
// GET /api/status right after "ok" could observe the PRE-join state if
// CONNECTING weren't set until start_sta_join() got around to it. do_set_mode()
// sets s_wifi.state = WIFI_PROV_STATE_CONNECTING itself, on the owner task,
// before returning -- before the reply is visible to the waiting producer --
// and defers the actual radio join to start_sta_join(), which owner_task()
// runs only AFTER replying (out_join_after_reply).
static void test_do_set_mode_home_sets_connecting_and_defers_the_join(void)
{
    TEST_SECTION("do_set_mode() HOME branch sets CONNECTING and defers the join to after the reply");
    memset(&s_wifi, 0, sizeof(s_wifi));
    g_stub_wifi_connect_calls = 0;

    // Seed a saved network so the HOME branch takes the join-pending path
    // rather than the "no saved network" branch.
    bool seed_join_after_reply = false;
    esp_err_t seed_err = do_add_network("TestSSID", "TestPassword1", &seed_join_after_reply);
    TEST_CHECK(seed_err == ESP_OK, "seeding a saved network succeeds");
    g_stub_wifi_connect_calls = 0; // do_add_network() itself must not have joined either; reset for a clean assertion
    s_wifi.state = WIFI_PROV_STATE_AP_MODE; // do_add_network() already set CONNECTING; reset so the assert below only passes if do_set_mode() itself sets it

    bool join_after_reply = false;
    esp_err_t err = do_set_mode(WIFI_PROV_MODE_HOME, &join_after_reply);

    TEST_CHECK(err == ESP_OK, "setting HOME mode with a saved network succeeds");
    TEST_CHECK(join_after_reply, "do_set_mode() HOME branch asks the owner to join AFTER it replies");
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTING,
               "state flips to CONNECTING synchronously, before the reply is visible to the producer");
    TEST_CHECK(g_stub_wifi_connect_calls == 0,
               "do_set_mode() itself never calls esp_wifi_connect() -- only start_sta_join(), "
               "run later by owner_task(), does that");
}

// wifi_prov_is_unprovisioned() opens /wifi, /networks and /scan with no
// session (ROUTE_TIER_WIFI_SETUP). It must read true ONLY with no saved STA
// network: every other state, and UNPROVISIONED with a network saved (a
// future AP-fallback path reusing that state), must read false.
static void test_is_unprovisioned_requires_no_saved_network(void)
{
    TEST_SECTION("wifi_prov_is_unprovisioned() -- true only for UNPROVISIONED with zero saved networks");
    memset(&s_wifi, 0, sizeof(s_wifi));
    TEST_CHECK(!wifi_prov_is_unprovisioned(), "zeroed state (AP_MODE) is not unprovisioned");

    s_wifi.state = WIFI_PROV_STATE_UNPROVISIONED;
    TEST_CHECK(wifi_prov_is_unprovisioned(), "UNPROVISIONED with no saved network is unprovisioned");

    const wifi_prov_state_t others[] = { WIFI_PROV_STATE_AP_MODE, WIFI_PROV_STATE_CONNECTING,
                                         WIFI_PROV_STATE_CONNECTED, WIFI_PROV_STATE_RECONNECTING };
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        s_wifi.state = others[i];
        TEST_CHECK(!wifi_prov_is_unprovisioned(), "any non-UNPROVISIONED state is not unprovisioned");
    }

    s_wifi.state = WIFI_PROV_STATE_UNPROVISIONED;
    s_wifi.saved_nets.count = 1;
    TEST_CHECK(!wifi_prov_is_unprovisioned(),
               "UNPROVISIONED with a saved network (AP fallback with credentials) is NOT unprovisioned");
    memset(&s_wifi, 0, sizeof(s_wifi));
}

static void test_ap_fallback_tick_raises_ap_after_timeout(void)
{
    TEST_SECTION("do_ap_fallback_tick -- station never joined by the time the timer fires: bring the AP up "
                 "(2026-09-28 owner request: fail -> AP, WIFI_STA_CONNECT_TIMEOUT_MS now 60s)");

    reset_state();
    s_wifi.state = WIFI_PROV_STATE_CONNECTING; // still trying to join when the timer fired
    g_stub_wifi_mode = WIFI_MODE_STA;          // not associated -- reconcile_sta_state() must not find a live link
    g_stub_ap_info_result = ESP_FAIL; // not associated -- esp_wifi_sta_get_ap_info() fails
    g_stub_wifi_set_mode_calls = 0;

    do_ap_fallback_tick();

    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_RECONNECTING, "falls back to RECONNECTING once the AP is raised");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 1, "esp_wifi_set_mode(APSTA) was called to raise the AP");
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_APSTA, "radio mode is now APSTA -- home STA config is preserved");
}

// AUDIT_WIFI LOW-3: a failed set_mode(APSTA) must re-arm the one-shot timer.
static void test_ap_fallback_tick_rearms_on_set_mode_failure(void)
{
    TEST_SECTION("do_ap_fallback_tick -- esp_wifi_set_mode(APSTA) fails: the fallback timer is re-armed "
                 "(AUDIT_WIFI LOW-3)");
    reset_state();
    static int dummy_timer;
    s_wifi.ap_fallback_timer = (esp_timer_handle_t)&dummy_timer;
    s_wifi.state = WIFI_PROV_STATE_CONNECTING;
    g_stub_wifi_mode = WIFI_MODE_STA;
    g_stub_ap_info_result = ESP_FAIL;
    g_stub_wifi_set_mode_result = ESP_FAIL;
    s_stub_timer_start_once_calls = 0;
    do_ap_fallback_tick();
    TEST_CHECK(s_stub_timer_start_once_calls == 1, "failure re-arms the fallback timer");
    TEST_CHECK(!s_wifi.ap_fallback_active, "AP not marked up after a failed bring-up");
    g_stub_wifi_set_mode_result = ESP_OK;
    s_stub_timer_start_once_calls = 0;
    do_ap_fallback_tick();
    TEST_CHECK(s_stub_timer_start_once_calls == 0 && s_wifi.ap_fallback_active, "success does not re-arm");
    g_stub_ap_info_result = ESP_OK;
    memset(&s_wifi, 0, sizeof(s_wifi));
}

// The last saved network was forgotten while its link was up; when that link drops the board must be reachable at once.
static void test_forgotten_last_network_opens_setup_ap(void)
{
    TEST_SECTION("last network forgotten, link drops: UNPROVISIONED and the setup AP opens without a restart");
    reset_state();
    static int dummy_timer;
    s_wifi.ap_fallback_timer = (esp_timer_handle_t)&dummy_timer;
    s_wifi.state = WIFI_PROV_STATE_CONNECTED;
    s_wifi.saved_nets.count = 0;
    g_stub_wifi_mode = WIFI_MODE_STA;
    g_stub_wifi_set_mode_calls = 0;
    do_ev_sta_disconnected_att(8, s_wifi.att.no);
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_UNPROVISIONED, "state is UNPROVISIONED");
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_AP, "the setup AP is open");
    do_ev_sta_disconnected_att(8, s_wifi.att.no);
    TEST_CHECK(g_stub_wifi_set_mode_calls == 1, "an open AP is left alone (its clients stay)");
    g_stub_wifi_mode = WIFI_MODE_STA;
    g_stub_wifi_set_mode_result = ESP_FAIL;
    s_stub_timer_start_once_calls = 0;
    do_ev_sta_disconnected_att(8, s_wifi.att.no);
    TEST_CHECK(s_stub_timer_start_once_calls == 1, "a failed bring-up arms the fallback timer");
    g_stub_wifi_set_mode_result = ESP_OK;
    memset(&s_wifi, 0, sizeof(s_wifi));
}

// AUDIT_WIFI LOW-2: losing the lease must reach the disconnect handler.
static void test_lost_ip_event_posts_disconnect_handling(void)
{
    TEST_SECTION("on_ip_event -- STA_LOST_IP posts the disconnect command (AUDIT_WIFI LOW-2)");
    reset_state();
    g_stub_queue_send_calls = 0;
    on_ip_event(NULL, IP_EVENT, IP_EVENT_STA_LOST_IP, NULL);
    TEST_CHECK(g_stub_queue_send_calls == 1 && g_stub_last_queue_item[0] == (unsigned char)CMD_EV_STA_DISCONNECTED,
               "LOST_IP posts CMD_EV_STA_DISCONNECTED");
    g_stub_queue_send_calls = 0;
    on_ip_event(NULL, IP_EVENT, 99, NULL);
    TEST_CHECK(g_stub_queue_send_calls == 0, "unrelated IP event posts nothing");
    memset(&s_wifi, 0, sizeof(s_wifi));
}

// AUDIT_WIFI LOW-1: rescan timer creation is retried, not log-only.
static void test_rescan_timer_ensure(void)
{
    TEST_SECTION("rescan_timer_ensure -- creates once, idempotent (AUDIT_WIFI LOW-1)");
    reset_state();
    s_wifi.rescan_timer = NULL;
    TEST_CHECK(rescan_timer_ensure() && s_wifi.rescan_timer != NULL, "creates the timer when absent");
    esp_timer_handle_t h = s_wifi.rescan_timer;
    TEST_CHECK(rescan_timer_ensure() && s_wifi.rescan_timer == h, "second call is a no-op");
    memset(&s_wifi, 0, sizeof(s_wifi));
}

// AUDIT_WIFI LOW-6: missed disconnect noticed even while AP teardown is deferred.
static void test_rescan_missed_disconnect_with_deferred_teardown(void)
{
    TEST_SECTION("do_rescan_tick -- missed disconnect while the AP teardown is deferred (AUDIT_WIFI LOW-6)");
    reset_state();
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    s_wifi.saved_nets.count = 1;
    s_wifi.state = WIFI_PROV_STATE_CONNECTED;
    s_wifi.ap_pending_teardown = true;
    g_stub_web_auth_enabled = true;
    g_stub_any_ap_session_active = true; /* teardown stays deferred */
    g_stub_wifi_connect_calls = 0;
    g_stub_ap_info_result = ESP_OK;
    do_rescan_tick(); /* clear debounce */
    g_stub_ap_info_result = ESP_FAIL;
    do_rescan_tick();
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTED, "first unassociated tick only debounced");
    do_rescan_tick();
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_RECONNECTING, "second tick runs disconnect handling despite deferral");
    TEST_CHECK(!s_wifi.ap_pending_teardown, "pending teardown cleared by the disconnect");
    g_stub_ap_info_result = ESP_OK;
    g_stub_web_auth_enabled = false;
    g_stub_any_ap_session_active = false;
    memset(&s_wifi, 0, sizeof(s_wifi));
}

static void test_got_ip_defers_ap_teardown_while_ap_session_active(void)
{
    TEST_SECTION("do_ev_got_ip -- home Wi-Fi back, web auth ON and an AP-origin session IS active: "
                 "AP teardown is deferred, never cut off a logged-in AP operator");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING; // was in fallback, home came back
    g_stub_web_auth_enabled = true;
    g_stub_any_ap_session_active = true;

    do_ev_got_ip();

    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTED, "join still reaches CONNECTED");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 0, "esp_wifi_set_mode() is NOT called -- AP teardown deferred");
    TEST_CHECK(s_wifi.ap_pending_teardown, "ap_pending_teardown is set so do_rescan_tick() retries later");
}

// *** 2026-09-29 owner decision, and the actual regression test for the bug
// report: a LAN-only admin session (e.g. the PC's MCP tools, which reach the
// board over the home LAN and never through the fallback AP) must NOT defer
// AP teardown by itself. At this layer, "no AP session" (g_stub_any_ap_session_active
// == false) is exactly what a LAN-only session looks like -- the fake models
// the production seam's AP-scoped answer, and the LAN-vs-AP distinction
// itself is proven at the lower layer in test_http_session_iface.c's
// test_any_ap_session_active() (a session touched only over the LAN never
// makes http_auth_any_ap_session_active() true). Before the 2026-09-29 fix,
// ap_teardown_should_defer() asked the broader http_auth_any_session_active()
// instead, which WOULD have deferred here even with zero AP clients, purely
// because SOME session (anywhere) was live -- this test would have failed
// against that old logic. ***
static void test_got_ip_drops_ap_for_lan_only_session_even_with_auth_on(void)
{
    TEST_SECTION("do_ev_got_ip -- home Wi-Fi back, web auth ON, a LAN-only admin session exists but NO AP "
                 "session and NO AP client: AP comes down immediately (2026-09-29 fix -- a LAN session must "
                 "never defer AP teardown by itself)");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING;
    g_stub_web_auth_enabled = true;
    g_stub_any_session_active = true;     // the LAN-only session itself IS active (review fix, round 2) --
                                           // makes this a genuine regression test: a revert to the old,
                                           // broader http_auth_any_session_active() call would defer here
                                           // (some session is active) and fail this test's own assertions,
                                           // not merely fail to link.
    g_stub_any_ap_session_active = false; // but no session was ever used over the AP
    g_stub_ap_sta_count = 0;              // and nothing is physically associated to the AP radio

    do_ev_got_ip();

    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTED, "join reaches CONNECTED");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 1,
               "AP is torn down immediately -- a LAN-only session must not hold it up");
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_STA, "radio mode is STA-only");
    TEST_CHECK(!s_wifi.ap_pending_teardown, "nothing left pending");
}

// *** 2026-09-29 judgment call (explicitly requested by the task): with auth
// ON, a station physically connected to the AP radio but with NO session yet
// (e.g. mid-login, still typing a password on the captive page) also defers
// -- chosen deliberately in the direction of never stranding a connecting
// operator over the more convenient early teardown. This is the OR half of
// ap_teardown_should_defer()'s auth-on branch. ***
static void test_got_ip_defers_ap_teardown_auth_on_with_ap_client_but_no_session(void)
{
    TEST_SECTION("do_ev_got_ip -- web auth ON, no session at all, but a client IS associated to the fallback "
                 "AP (mid-login): teardown deferred (2026-09-29 judgment call)");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING;
    s_wifi.started = true; // AP fallback already brought the radio up (APSTA)
    g_stub_wifi_mode = WIFI_MODE_APSTA;
    g_stub_web_auth_enabled = true;
    g_stub_any_ap_session_active = false; // no session yet -- still on the login page
    g_stub_ap_sta_count = 1;

    do_ev_got_ip();

    TEST_CHECK(g_stub_wifi_set_mode_calls == 0,
               "AP teardown deferred -- a connected-but-unauthenticated station may be mid-login");
    TEST_CHECK(s_wifi.ap_pending_teardown, "ap_pending_teardown recorded");
}

static void test_got_ip_drops_ap_when_no_session_active(void)
{
    TEST_SECTION("do_ev_got_ip -- home Wi-Fi back, web auth ON but NO AP session and NO AP client: "
                 "AP comes down immediately");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING;
    g_stub_web_auth_enabled = true;
    g_stub_any_ap_session_active = false;

    do_ev_got_ip();

    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTED, "join reaches CONNECTED");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 1, "AP is torn down immediately -- nobody logged in");
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_STA, "radio mode is STA-only");
    TEST_CHECK(!s_wifi.ap_pending_teardown, "nothing left pending");
}

static void test_got_ip_defers_ap_teardown_auth_off_with_ap_client(void)
{
    TEST_SECTION("do_ev_got_ip -- web auth OFF, a client IS associated to the fallback AP: teardown deferred "
                 "(the auth-off honest-signal branch of ap_teardown_should_defer())");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING;
    s_wifi.started = true; // AP fallback already brought the radio up (APSTA)
    g_stub_wifi_mode = WIFI_MODE_APSTA;
    g_stub_web_auth_enabled = false;
    g_stub_ap_sta_count = 1;

    do_ev_got_ip();

    TEST_CHECK(g_stub_wifi_set_mode_calls == 0, "AP teardown deferred while a client is still on the AP");
    TEST_CHECK(s_wifi.ap_pending_teardown, "ap_pending_teardown recorded");
}

static void test_got_ip_drops_ap_auth_off_no_ap_client(void)
{
    TEST_SECTION("do_ev_got_ip -- web auth OFF, no client on the AP: AP comes down immediately");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING;
    g_stub_web_auth_enabled = false;
    g_stub_ap_sta_count = 0;

    do_ev_got_ip();

    TEST_CHECK(g_stub_wifi_set_mode_calls == 1, "AP torn down -- no client to protect");
    TEST_CHECK(!s_wifi.ap_pending_teardown, "nothing left pending");
}

static void test_confirm_static_reachable_defers_ap_teardown_while_session_active(void)
{
    TEST_SECTION("do_confirm_static_reachable -- static join confirmed reachable but a session is active: "
                 "AP teardown deferred, same gate as the DHCP path");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    s_wifi.static_ip_confirmed = false;
    s_wifi.state = WIFI_PROV_STATE_CONNECTED;
    g_stub_web_auth_enabled = true;
    g_stub_any_ap_session_active = true;

    do_confirm_static_reachable();

    TEST_CHECK(s_wifi.static_ip_confirmed, "static_ip_confirmed still records regardless of the gate");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 0, "AP teardown deferred -- a session is active");
    TEST_CHECK(s_wifi.ap_pending_teardown, "ap_pending_teardown recorded for do_rescan_tick() to retry");
}

static void test_rescan_tick_retries_deferred_teardown_until_session_ends(void)
{
    TEST_SECTION("do_rescan_tick -- retries a deferred AP teardown every tick, completing it once nobody's "
                 "logged in any more (reuses the existing 30s rescan cadence, no new timer)");

    reset_state();
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    s_wifi.state = WIFI_PROV_STATE_CONNECTED;
    s_wifi.ap_pending_teardown = true;
    g_stub_web_auth_enabled = true;
    g_stub_any_ap_session_active = true;

    do_rescan_tick();
    TEST_CHECK(g_stub_wifi_set_mode_calls == 0, "still logged in on this tick -- AP left up, retried next tick");
    TEST_CHECK(s_wifi.ap_pending_teardown, "still pending");

    g_stub_any_ap_session_active = false; // the operator logged out (or session expired) between ticks
    do_rescan_tick();
    TEST_CHECK(g_stub_wifi_set_mode_calls == 1, "nobody logged in any more -- the deferred teardown completes");
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_STA, "radio mode is now STA-only");
    TEST_CHECK(!s_wifi.ap_pending_teardown, "flag cleared once the teardown actually runs");
}

static void test_ap_fallback_tick_leaves_running_ap_alone(void)
{
    TEST_SECTION("do_ap_fallback_tick -- AP already up (APSTA): no set_mode/apply_ap_config on the live AP, "
                 "just record the fallback (2026-09-28 review fix)");

    reset_state();
    s_wifi.state = WIFI_PROV_STATE_CONNECTING;
    g_stub_wifi_mode = WIFI_MODE_APSTA; // boot join / start_sta_join() already run APSTA
    g_stub_ap_info_result = ESP_FAIL;

    do_ap_fallback_tick();

    TEST_CHECK(g_stub_wifi_set_mode_calls == 0, "the running AP is not re-applied (would disrupt its clients)");
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_RECONNECTING, "state still records the fallback");
    TEST_CHECK(s_wifi.ap_fallback_active, "ap_fallback_active set -- retries move to the rescan cadence");
}

static void test_disconnect_while_fallback_ap_up_waits_for_rescan(void)
{
    TEST_SECTION("do_ev_sta_disconnected -- fallback AP up: no immediate esp_wifi_connect() retry loop "
                 "(2026-09-28 review fix); before the fallback, retries stay immediate");

    reset_state();
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    s_wifi.saved_nets.count = 1;
    s_wifi.state = WIFI_PROV_STATE_CONNECTING;
    g_stub_ap_info_result = ESP_FAIL; // really down -- reconcile_sta_state() finds no live link
    g_stub_wifi_connect_calls = 0;

    s_wifi.ap_fallback_active = false;
    do_ev_sta_disconnected(0);
    TEST_CHECK(g_stub_wifi_connect_calls == 1, "inside the join timeout window: immediate retry, as before");

    s_wifi.ap_fallback_active = true;
    s_wifi.ap_pending_teardown = true; // stale from an earlier deferred teardown
    do_ev_sta_disconnected(0);
    TEST_CHECK(g_stub_wifi_connect_calls == 1, "fallback AP up: NO immediate retry -- do_rescan_tick() owns it");
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_RECONNECTING, "state is RECONNECTING");
    TEST_CHECK(!s_wifi.ap_pending_teardown, "a real disconnect clears the now-meaningless pending teardown");

    do_rescan_tick();
    TEST_CHECK(g_stub_wifi_connect_calls == 2, "the 30 s rescan tick is what retries the join");
    TEST_CHECK(s_wifi.ap_fallback_active, "still in fallback until a join lands");
    memset(&s_wifi, 0, sizeof(s_wifi));
}

static void test_rescan_tick_recovers_from_missed_disconnect_while_connected(void)
{
    TEST_SECTION("do_rescan_tick -- state CONNECTED but the driver reports not associated (the one "
                 "STA_DISCONNECTED event was dropped): debounced, then the disconnect path runs "
                 "(AUDIT_WIFI MED-1)");

    reset_state();
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    s_wifi.saved_nets.count = 1;
    s_wifi.state = WIFI_PROV_STATE_CONNECTED;
    g_stub_wifi_connect_calls = 0;

    g_stub_ap_info_result = ESP_OK; // associated: clears any debounce left by an earlier test
    do_rescan_tick();
    TEST_CHECK(g_stub_wifi_connect_calls == 0, "associated: no reconnect");
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTED, "associated: state untouched");

    g_stub_ap_info_result = ESP_FAIL;
    do_rescan_tick();
    TEST_CHECK(g_stub_wifi_connect_calls == 0, "first unassociated tick is only debounced");
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTED, "first unassociated tick: state untouched");

    g_stub_ap_info_result = ESP_OK; // blip healed before the second tick
    do_rescan_tick();
    g_stub_ap_info_result = ESP_FAIL;
    do_rescan_tick();
    TEST_CHECK(g_stub_wifi_connect_calls == 0, "debounce restarts after an associated tick");

    do_rescan_tick();
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_RECONNECTING, "second consecutive tick: state leaves CONNECTED");
    TEST_CHECK(g_stub_wifi_connect_calls == 1, "second consecutive tick: esp_wifi_connect() issued");
    memset(&s_wifi, 0, sizeof(s_wifi));
}

static void test_reconcile_sta_state_drops_ap_when_link_regained(void)
{
    TEST_SECTION("reconcile_sta_state -- IP lost then regained without a fresh GOT_IP event (e.g. a dropped "
                 "queued event, or LOST_IP/GOT_IP with nothing watching for it): the ground-truth repair now "
                 "also drops the fallback AP, not just the state field (2026-09-28 follow-up)");

    reset_state();
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING; // stale -- the station actually reconnected already
    s_wifi.ap_fallback_active = true;            // the fallback AP is up from the earlier drop
    s_wifi.sta_netif = esp_netif_create_default_wifi_sta(); // sta_link_is_live() bails out early without one
    g_stub_ap_info_result = ESP_OK;              // associated
    g_stub_netif_ip_addr = 0x0101A8C0;            // and holds a real lease -- link is genuinely live
    g_stub_web_auth_enabled = false;
    g_stub_ap_sta_count = 0;                     // nobody on the AP -- teardown must not be deferred

    bool live = reconcile_sta_state();

    TEST_CHECK(live, "reconcile_sta_state() reports the link live");
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTED, "state corrected to CONNECTED");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 1, "the fallback AP is torn down, not left stranded up");
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_STA, "radio mode is now STA-only");
    TEST_CHECK(!s_wifi.ap_fallback_active, "ap_fallback_active cleared");
    TEST_CHECK(!s_wifi.ap_pending_teardown, "nothing left pending");
}

static void test_reconcile_sta_state_defers_ap_drop_while_session_active(void)
{
    TEST_SECTION("reconcile_sta_state -- link regained the same way, but a web session is still active: "
                 "teardown defers exactly like a normal reconnect, not torn down out from under an operator");

    reset_state();
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING;
    s_wifi.ap_fallback_active = true;
    s_wifi.sta_netif = esp_netif_create_default_wifi_sta();
    g_stub_ap_info_result = ESP_OK;
    g_stub_netif_ip_addr = 0x0101A8C0;
    g_stub_web_auth_enabled = true;
    g_stub_any_ap_session_active = true;

    bool live = reconcile_sta_state();

    TEST_CHECK(live, "link still reported live");
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_CONNECTED, "state still corrected to CONNECTED");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 0, "AP teardown deferred -- a session is active");
    TEST_CHECK(s_wifi.ap_pending_teardown, "ap_pending_teardown set so do_rescan_tick() retries later");
    TEST_CHECK(s_wifi.ap_fallback_active, "ap_fallback_active untouched while deferred (AP still up)");
}

static void test_reconcile_sta_state_no_ap_action_when_state_already_agreed(void)
{
    TEST_SECTION("reconcile_sta_state -- state already says CONNECTED (nothing to repair): no AP action is "
                 "taken on every live-link tick, only when a disagreement is actually found and fixed");

    reset_state();
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_CONNECTED; // already agrees with the live link
    s_wifi.ap_fallback_active = true;         // e.g. a deferred teardown mid-flight, owned by do_rescan_tick()
    s_wifi.sta_netif = esp_netif_create_default_wifi_sta();
    g_stub_ap_info_result = ESP_OK;
    g_stub_netif_ip_addr = 0x0101A8C0;

    bool live = reconcile_sta_state();

    TEST_CHECK(live, "link reported live");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 0,
               "no radio call -- state already agreed, so this path leaves the fallback-AP decision to "
               "whichever path is already driving it (do_rescan_tick()'s existing pending-teardown recheck)");
}

static void test_reconcile_sta_state_never_touches_operator_chosen_ap(void)
{
    TEST_SECTION("reconcile_sta_state -- mode == WIFI_PROV_MODE_AP (operator's deliberate AP choice): a live "
                 "station link never tears the AP down");

    reset_state();
    s_wifi.mode = WIFI_PROV_MODE_AP;
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_AP_MODE;
    s_wifi.sta_netif = esp_netif_create_default_wifi_sta();
    g_stub_wifi_mode = WIFI_MODE_AP;
    g_stub_ap_info_result = ESP_OK;
    g_stub_netif_ip_addr = 0x0101A8C0;

    bool live = reconcile_sta_state();

    TEST_CHECK(!live, "AP mode: reconcile reports not-live without looking at the station");
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_AP_MODE, "state left at AP_MODE");
    TEST_CHECK(g_stub_wifi_set_mode_calls == 0, "no radio call -- the operator-chosen AP stays up");
}

static void test_got_ip_after_reconcile_dropped_ap_is_a_no_op(void)
{
    TEST_SECTION("try_drop_fallback_ap_after_join -- reconcile_sta_state() already dropped the AP, then a queued "
                 "GOT_IP arrives while a session is active: no second set_mode, no false pending teardown");

    reset_state();
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING;
    s_wifi.ap_fallback_active = true;
    s_wifi.sta_netif = esp_netif_create_default_wifi_sta();
    g_stub_ap_info_result = ESP_OK;
    g_stub_netif_ip_addr = 0x0101A8C0;

    (void)reconcile_sta_state();
    TEST_CHECK(g_stub_wifi_set_mode_calls == 1 && g_stub_wifi_mode == WIFI_MODE_STA, "setup: reconcile dropped the AP");

    g_stub_web_auth_enabled = true;
    g_stub_any_ap_session_active = true;
    do_ev_got_ip();

    TEST_CHECK(g_stub_wifi_set_mode_calls == 1, "no redundant esp_wifi_set_mode(STA)");
    TEST_CHECK(!s_wifi.ap_pending_teardown, "no pending teardown reported for an AP that is not running");
    TEST_CHECK(!s_wifi.ap_fallback_active, "ap_fallback_active stays cleared");
}

static void test_teardown_and_mode_changes_clear_fallback_active(void)
{
    TEST_SECTION("ap_fallback_active -- cleared by an actual AP teardown and by a switch to AP mode");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING;
    s_wifi.ap_fallback_active = true;
    do_ev_got_ip();
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_STA, "setup: AP torn down (nobody logged in)");
    TEST_CHECK(!s_wifi.ap_fallback_active, "teardown clears ap_fallback_active");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_DHCP;
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING;
    s_wifi.ap_fallback_active = true;
    g_stub_web_auth_enabled = true;
    g_stub_any_ap_session_active = true;
    do_ev_got_ip();
    TEST_CHECK(s_wifi.ap_fallback_active, "a DEFERRED teardown keeps ap_fallback_active (AP still up)");

    bool join_after = true;
    do_set_mode(WIFI_PROV_MODE_AP, &join_after);
    TEST_CHECK(!s_wifi.ap_fallback_active, "switch to AP mode clears ap_fallback_active");
    TEST_CHECK(!s_wifi.ap_pending_teardown, "switch to AP mode clears ap_pending_teardown");
    TEST_CHECK(!wifi_prov_get_ap_pending_teardown(), "/status and the LCD no longer report [AP kept up]");
    memset(&s_wifi, 0, sizeof(s_wifi));
}

// Review fix (2026-09-29, round 2): wifi_prov_request_arrived_on_ap() itself
// had no direct test coverage -- the do_ev_got_ip() tests above only ever
// drive it indirectly via g_stub_any_ap_session_active, so its own AF_INET/
// AF_INET6/failure branches were never exercised. These four cover the
// detector directly: a plain-AF_INET socket (a non-IPv6 build config, kept
// for robustness), an IPv4-mapped AF_INET6 socket reporting the AP's own
// address (the real shape on this board's CONFIG_LWIP_IPV6=y build), the
// same mapped shape for an ordinary LAN address, and a getsockname()
// failure. See sockaddr_is_ap_default_ip()'s own comment in wifi_prov_link.c
// and stubs/lwip/sockets.h's g_stub_getsockname_family comment.
static void test_arrived_on_ap_plain_af_inet_not_matching(void)
{
    TEST_SECTION("wifi_prov_request_arrived_on_ap() -- plain AF_INET family, stub can't populate a real "
                 "address behind it, so this covers the AF_INET branch reporting no match");

    reset_state();
    g_stub_getsockname_result = 0;
    g_stub_getsockname_family = AF_INET;
    strcpy(g_stub_local_ip, "0.0.0.0");

    TEST_CHECK(!wifi_prov_request_arrived_on_ap(3), "AF_INET branch taken, zero address does not match the AP IP");
}

static void test_arrived_on_ap_v4_mapped_af_inet6_matches(void)
{
    TEST_SECTION("wifi_prov_request_arrived_on_ap() -- IPv4-mapped AF_INET6 reporting the AP's own address "
                 "(::ffff:192.168.4.1, the real shape observed on hardware): true");

    reset_state();
    g_stub_getsockname_result = 0;
    g_stub_getsockname_family = AF_INET6;
    strcpy(g_stub_local_ip, "::ffff:192.168.4.1");

    TEST_CHECK(wifi_prov_request_arrived_on_ap(3), "IPv4-mapped AF_INET6 AP address is recognized");
}

static void test_arrived_on_ap_v4_mapped_af_inet6_lan_address_no_match(void)
{
    TEST_SECTION("wifi_prov_request_arrived_on_ap() -- IPv4-mapped AF_INET6 reporting an ordinary LAN "
                 "address: false");

    reset_state();
    g_stub_getsockname_result = 0;
    g_stub_getsockname_family = AF_INET6;
    strcpy(g_stub_local_ip, "::ffff:192.168.1.50");

    TEST_CHECK(!wifi_prov_request_arrived_on_ap(3), "a LAN address, even IPv4-mapped, never reads as the AP");
}

static void test_arrived_on_ap_getsockname_failure_fails_closed(void)
{
    TEST_SECTION("wifi_prov_request_arrived_on_ap() -- getsockname() fails: reports 'not AP' (fail closed)");

    reset_state();
    g_stub_getsockname_result = -1;

    TEST_CHECK(!wifi_prov_request_arrived_on_ap(3), "an uninspectable socket is never reported as the AP");
}

// Review fix (2026-09-29, round 3): the four tests above never actually
// exercised the AF_INET *positive*-match branch (stubs/lwip/sockets.h's
// inet_ntop() used to ignore af entirely, so a plain-AF_INET call always got
// back whatever string a mapped-AF_INET6 test happened to leave behind) and
// never covered the uppercase "::FFFF:" prefix lwIP is documented to print.
// The stub's inet_ntop() now actually honours `af`: it returns "0.0.0.0" when
// `af` disagrees with the family marker getsockname() left at `src`, and
// g_stub_local_ip verbatim otherwise (see its own comment). The "::ffff:"/
// "::FFFF:" prefix stripping happens in production code, in
// get_local_ipv4_string() -- not in this stub.
static void test_arrived_on_ap_plain_af_inet_matches(void)
{
    TEST_SECTION("wifi_prov_request_arrived_on_ap() -- plain AF_INET family reporting the AP's own address: true");

    reset_state();
    g_stub_getsockname_result = 0;
    g_stub_getsockname_family = AF_INET;
    strcpy(g_stub_local_ip, "192.168.4.1");

    TEST_CHECK(wifi_prov_request_arrived_on_ap(3), "AF_INET branch taken, exact AP address matches");
}

static void test_arrived_on_ap_v4_mapped_af_inet6_uppercase_matches(void)
{
    TEST_SECTION("wifi_prov_request_arrived_on_ap() -- uppercase \"::FFFF:\" prefix (lwIP's own documented "
                 "case) is still recognized");

    reset_state();
    g_stub_getsockname_result = 0;
    g_stub_getsockname_family = AF_INET6;
    strcpy(g_stub_local_ip, "::FFFF:192.168.4.1");

    TEST_CHECK(wifi_prov_request_arrived_on_ap(3), "uppercase-prefixed IPv4-mapped AP address is recognized");
}

// Review fix (2026-09-29, round 3): wifi_prov_note_possible_static_reachability()'s
// own MEDIUM bug -- it read getsockname() into a plain sockaddr_in and always
// called inet_ntop(AF_INET, ...), so on this board's CONFIG_LWIP_IPV6=y
// build (the httpd socket is PF_INET6, family AF_INET6) it always saw
// "0.0.0.0" and never confirmed static-IP reachability. The existing
// test_static_wrong_address_keeps_ap_up()/test_static_correct_address_would_confirm()
// above pin g_stub_getsockname_family to AF_INET so their long-standing
// plain-string assertions keep meaning what they always meant; these three
// cover the fix itself, now that get_local_ipv4_string() (shared with
// wifi_prov_request_arrived_on_ap()) handles both families.
static void test_static_reachability_af_inet_matches(void)
{
    TEST_SECTION("wifi_prov_note_possible_static_reachability() -- plain AF_INET family, exact match posts");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    s_wifi.static_ip_confirmed = false;
    g_stub_getsockname_family = AF_INET;
    strcpy(g_stub_local_ip, "192.168.1.50");

    wifi_prov_note_possible_static_reachability(3);
    TEST_CHECK(g_stub_queue_send_calls == 1, "AF_INET exact match posts CMD_CONFIRM_STATIC_REACHABLE");
}

static void test_static_reachability_v4_mapped_af_inet6_matches(void)
{
    TEST_SECTION("wifi_prov_note_possible_static_reachability() -- IPv4-mapped AF_INET6 (the real shape on "
                 "hardware), exact match posts");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    s_wifi.static_ip_confirmed = false;
    g_stub_getsockname_family = AF_INET6;
    strcpy(g_stub_local_ip, "::ffff:192.168.1.50");

    wifi_prov_note_possible_static_reachability(3);
    TEST_CHECK(g_stub_queue_send_calls == 1,
               "mapped-AF_INET6 exact match posts CMD_CONFIRM_STATIC_REACHABLE -- this is the fix: before "
               "it, this case always read as \"0.0.0.0\" and never posted");
}

static void test_static_reachability_v4_mapped_af_inet6_no_match(void)
{
    TEST_SECTION("wifi_prov_note_possible_static_reachability() -- IPv4-mapped AF_INET6, non-matching "
                 "address does not post");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.1.50");
    s_wifi.static_ip_confirmed = false;
    g_stub_getsockname_family = AF_INET6;
    strcpy(g_stub_local_ip, "::ffff:192.168.4.1"); // the fallback AP's own address, not the static one

    wifi_prov_note_possible_static_reachability(3);
    TEST_CHECK(g_stub_queue_send_calls == 0, "a mismatched mapped address must not post");
    TEST_CHECK(!s_wifi.static_ip_confirmed, "still unconfirmed");
}

// Review fix (2026-09-29, round 3): a legacy 192.168.4.x static IP persisted
// in NVS from before wifi_prov_set_static_ip() refused to write one -- the
// setter guard can't protect a config that predates it, so
// wifi_prov_note_possible_static_reachability() must refuse to CONFIRM one
// too, even on an exact match. Without this guard an AP client's own request
// would "confirm" the AP's own address as reachable and tear the AP down out
// from under itself.
static void test_static_reachability_refuses_legacy_ap_subnet_static_ip(void)
{
    TEST_SECTION("wifi_prov_note_possible_static_reachability() -- refuses to confirm a legacy "
                 "192.168.4.x static IP already in NVS, even on an exact match");

    reset_state();
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "192.168.4.50"); // legacy value; the setter would refuse this today
    s_wifi.static_ip_confirmed = false;
    g_stub_getsockname_family = AF_INET;
    strcpy(g_stub_local_ip, "192.168.4.50"); // exact match to static_ip

    wifi_prov_note_possible_static_reachability(3);
    TEST_CHECK(g_stub_queue_send_calls == 0,
               "an exact match inside 192.168.4.0/24 must not post CMD_CONFIRM_STATIC_REACHABLE");
    TEST_CHECK(!s_wifi.static_ip_confirmed, "still unconfirmed -- never treated as proof");
}

// OWN, SEPARATE executable (build_host_tests.ps1's exe51), not part of the
// "main" combined executable this file used to live in: the fakes below for
// http_auth_policy_web_enabled()/http_auth_any_session_active() (added
// 2026-09-28 for wifi_prov_link.c's new ap_teardown_should_defer()) collide
// at link time with the REAL http_auth_policy_iface.c/http_session_iface.c
// that "main" also links for test_web_auth_login_http.c and friends -- same
// reasoning as test_time_sync.c's own move, see that file's header comment.
// So this file supplies its own g_test_count/g_test_failures and main(),
// same convention as test_time_sync.c.
int g_test_failures = 0;
int g_test_count = 0;

// ---- WIFI_REVIEW_2026-10-09 fixes ----

static void put_raw_saved_nets(const void *data, size_t len)
{
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition(WIFI_NVS_PARTITION) == HAL_OK, "setup: init wifi_nvs partition");
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, WIFI_NVS_PARTITION) == HAL_OK, "open");
    TEST_CHECK(hal_kv_set_blob(&h, NVS_KEY_SAVED_NETS, data, len) == HAL_OK, "seed saved_nets");
    hal_kv_commit(&h);
    hal_kv_close(&h);
}

static void test_dns_query_admission(void)
{
    TEST_SECTION("MED-1: dns_hijack answers only plain queries from the AP subnet (no responses, opcodes, port 53, off-subnet)");
    uint8_t q[12] = { 0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0 };
    const uint8_t ap_client_b[4] = { 192, 168, 4, 2 };
    const uint8_t off_b[4] = { 10, 0, 0, 5 };
    const uint8_t gw_b[4] = { 192, 168, 4, 1 };
    uint32_t ap_client, off, gw;
    memcpy(&ap_client, ap_client_b, 4);
    memcpy(&off, off_b, 4);
    memcpy(&gw, gw_b, 4);
    TEST_CHECK(wifi_prov_dns_query_acceptable(q, 12, ap_client, 40000), "plain query from an AP client is answered");
    uint8_t r[12];
    memcpy(r, q, 12);
    r[2] |= 0x80;
    TEST_CHECK(!wifi_prov_dns_query_acceptable(r, 12, ap_client, 40000), "QR=1 (a response) is dropped");
    uint8_t o[12];
    memcpy(o, q, 12);
    o[2] = 0x08; /* opcode 1 */
    TEST_CHECK(!wifi_prov_dns_query_acceptable(o, 12, ap_client, 40000), "non-zero opcode is dropped");
    TEST_CHECK(!wifi_prov_dns_query_acceptable(q, 12, ap_client, 53), "source port 53 is dropped (reflection loop)");
    TEST_CHECK(!wifi_prov_dns_query_acceptable(q, 11, ap_client, 40000), "short packet is dropped");
    TEST_CHECK(!wifi_prov_dns_query_acceptable(q, 12, off, 40000), "source outside the AP subnet is dropped");
    TEST_CHECK(!wifi_prov_dns_query_acceptable(q, 12, gw, 40000), "the AP's own address as source is dropped");
}

static void test_saved_nets_loader_hardening(void)
{
    TEST_SECTION("LOW-1/LOW-2: count > 8 refused, fields NUL-terminated; unreadable/newer record is present-but-unreadable");
    reset_state();
    saved_nets_blob_t b;
    memset(&b, 0, sizeof(b));
    b.version = SAVED_NETS_VERSION;
    b.count = 1;
    memset(b.nets[0].ssid, 'A', sizeof(b.nets[0].ssid));
    memset(b.nets[0].password, 'B', sizeof(b.nets[0].password));
    put_raw_saved_nets(&b, sizeof(b));
    saved_nets_blob_t rb;
    TEST_CHECK(nvs_load_saved_nets_from(WIFI_NVS_PARTITION, &rb) == ESP_OK && rb.count == 1, "unterminated record loads");
    TEST_CHECK(rb.nets[0].ssid[sizeof(rb.nets[0].ssid) - 1] == '\0', "ssid forced NUL-terminated");
    TEST_CHECK(rb.nets[0].password[sizeof(rb.nets[0].password) - 1] == '\0', "password forced NUL-terminated");
    TEST_CHECK(!s_saved_nets_refused, "a good record is not refused");

    b.count = 200;
    put_raw_saved_nets(&b, sizeof(b));
    TEST_CHECK(nvs_load_saved_nets_from(WIFI_NVS_PARTITION, &rb) == ESP_OK && rb.count == 0, "count > 8 loads as empty");
    TEST_CHECK(s_saved_nets_refused, "count > 8 marks the record refused");

    b.count = 1;
    b.version = SAVED_NETS_VERSION + 1;
    put_raw_saved_nets(&b, sizeof(b));
    reset_state();
    nvs_load_saved_nets();
    TEST_CHECK(s_saved_nets_refused, "newer-version record is refused");
    s_wifi.state = WIFI_PROV_STATE_UNPROVISIONED;
    TEST_CHECK(s_wifi.saved_nets.count == 0 && !wifi_prov_is_unprovisioned(),
               "refused record: board is NOT unprovisioned");
    s_wifi.started = true;
    TEST_CHECK(wifi_prov_add_network("home", 4, "password1", 9) == ESP_ERR_NOT_SUPPORTED, "add refused");
    TEST_CHECK(wifi_prov_forget_network("home", 4) == ESP_ERR_NOT_SUPPORTED, "forget refused");
    TEST_CHECK(g_stub_queue_send_calls == 0, "refused add/forget post nothing");
    saved_nets_blob_t after;
    size_t len = sizeof(after);
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_ONLY, WIFI_NVS_PARTITION) == HAL_OK, "reopen");
    TEST_CHECK(hal_kv_get_blob(&h, NVS_KEY_SAVED_NETS, &after, &len) == HAL_OK && len == sizeof(after) &&
                   after.version == SAVED_NETS_VERSION + 1 && after.count == 1,
               "the newer record is left untouched");
    hal_kv_close(&h);

    uint8_t junk[5] = { 1, 1, 0, 0, 0 };
    put_raw_saved_nets(junk, sizeof(junk));
    reset_state();
    nvs_load_saved_nets();
    TEST_CHECK(s_saved_nets_refused, "wrong-size record is refused");

    b.version = SAVED_NETS_VERSION + 1;
    put_raw_saved_nets(&b, sizeof(b));
    reset_state();
    memset(&s_legacy_single, 0, sizeof(s_legacy_single));
    s_legacy_single.has = true;
    strcpy(s_legacy_single.net.ssid, "oldnet");
    strcpy(s_legacy_single.net.password, "oldpass");
    nvs_load_saved_nets();
    len = sizeof(after);
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_ONLY, WIFI_NVS_PARTITION) == HAL_OK, "reopen");
    TEST_CHECK(hal_kv_get_blob(&h, NVS_KEY_SAVED_NETS, &after, &len) == HAL_OK && after.version == SAVED_NETS_VERSION + 1,
               "legacy migration does not overwrite a refused record");
    hal_kv_close(&h);
    memset(&s_legacy_single, 0, sizeof(s_legacy_single));
    s_saved_nets_refused = false;
}

static void test_ap_setters_reject_nul(void)
{
    TEST_SECTION("LOW-3: AP ssid/password setters refuse embedded NUL; shared arg validators agree");
    reset_state();
    s_wifi.started = true;
    TEST_CHECK(wifi_prov_set_ap_ssid("ab\0cd", 5) == ESP_ERR_INVALID_ARG, "ssid with NUL refused");
    TEST_CHECK(wifi_prov_set_ap_password("pass\0word1", 9) == ESP_ERR_INVALID_ARG, "password with NUL refused");
    TEST_CHECK(g_stub_queue_send_calls == 0, "nothing posted");
    TEST_CHECK(wifi_prov_set_ap_ssid("abcd", 4) == ESP_ERR_TIMEOUT, "clean ssid reaches the post");
    TEST_CHECK(wifi_prov_set_ap_password("password1", 9) == ESP_ERR_TIMEOUT, "clean password reaches the post");
    TEST_CHECK(!wifi_prov_ap_ssid_arg_valid("ab\0cd", 5) && wifi_prov_ap_ssid_arg_valid("abcd", 4), "ssid validator");
    TEST_CHECK(!wifi_prov_ap_password_arg_valid("pass\0word1", 9) && !wifi_prov_ap_password_arg_valid("short", 5) &&
                   wifi_prov_ap_password_arg_valid("", 0) && wifi_prov_ap_password_arg_valid("password1", 9),
               "password validator");
}

static void test_static_ip_strict_validation(void)
{
    TEST_SECTION("LOW-4: static IP config validation (contiguous mask, gateway in subnet, no special addresses, no shorthand)");
    TEST_CHECK(wifi_prov_static_ip_config_valid("192.168.1.50", "255.255.255.0", "192.168.1.1"), "normal config");
    TEST_CHECK(wifi_prov_static_ip_config_valid("10.0.0.5", "255.0.0.0", "10.0.0.1"), "/8 config");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("192.168.1.50", "255.0.255.0", "192.168.1.1"), "non-contiguous mask");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("192.168.1.50", "0.0.0.0", "192.168.1.1"), "zero mask");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("192.168.1.50", "255.255.255.255", "192.168.1.1"), "/32 mask");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("192.168.1.50", "255.255.255.0", "192.168.2.1"), "gateway outside subnet");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("0.0.0.0", "255.255.255.0", "192.168.1.1"), "0.0.0.0 ip");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("192.168.1.50", "255.255.255.0", "0.0.0.0"), "0.0.0.0 gateway");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("127.0.0.2", "255.0.0.0", "127.0.0.1"), "loopback");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("239.1.1.5", "255.0.0.0", "239.1.1.1"), "multicast");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("255.255.255.255", "255.255.255.0", "192.168.1.1"), "broadcast");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("192.168.1.0", "255.255.255.0", "192.168.1.1"), "network address as host");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("192.168.1.255", "255.255.255.0", "192.168.1.1"), "broadcast address as host");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("192.168.1.50", "255.255.255.0", "192.168.1.255"), "gateway = broadcast");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("192.168.1.50", "255.255.255.0", "192.168.1.50"), "gateway = ip");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("10.1", "255.255.255.0", "10.0.0.1"), "shorthand ip");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("192.168.001.50", "255.255.255.0", "192.168.1.1"), "leading zero");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("192.168.1.50 ", "255.255.255.0", "192.168.1.1"), "trailing space");
    TEST_CHECK(!wifi_prov_static_ip_config_valid("192.168.1.50", "255.255.255.0", ""), "empty gateway");
    reset_state();
    s_wifi.started = true;
    TEST_CHECK(wifi_prov_set_static_ip("10.1", "255.255.255.0", "10.0.0.1", NULL, NULL) == ESP_ERR_INVALID_ARG,
               "setter refuses shorthand");
    TEST_CHECK(wifi_prov_set_static_ip("192.168.1.50", "255.0.255.0", "192.168.1.1", NULL, NULL) == ESP_ERR_INVALID_ARG,
               "setter refuses non-contiguous mask");
    TEST_CHECK(wifi_prov_set_static_ip("192.168.1.50", "255.255.255.0", "192.168.1.1", "1.1", NULL) == ESP_ERR_INVALID_ARG,
               "setter refuses shorthand dns");
}

static void test_sta_wpa2_min_pmf_capable(void)
{
    TEST_SECTION("LOW-5: STA config requires WPA2 minimum, PMF capable but not required");
    reset_state();
    s_wifi.sta_netif = esp_netif_create_default_wifi_sta();
    test_set_attempt("home", "password1");
    apply_sta_config(s_wifi.att.ssid, s_wifi.att.password);
    wifi_config_t *c = stub_wifi_last_sta_cfg();
    TEST_CHECK(c->sta.threshold.authmode == WIFI_AUTH_WPA2_PSK, "authmode threshold is WPA2-PSK");
    TEST_CHECK(c->sta.pmf_cfg.capable && !c->sta.pmf_cfg.required, "PMF capable, not required");
}

static void test_status_ap_password_gate(void)
{
    TEST_SECTION("/api/wifi/status AP password view: only on_ap requests see it");
    TEST_CHECK(strcmp(wifi_prov_status_ap_password_view(true, "secretpw1"), "secretpw1") == 0, "on_ap sees it");
    TEST_CHECK(wifi_prov_status_ap_password_view(false, "secretpw1")[0] == '\0', "off-AP gets empty");
    TEST_CHECK(wifi_prov_status_ap_password_view(true, NULL)[0] == '\0', "NULL password is empty");
}

extern bool fake_kv_script_next_open_status(const char *namespace_name, hal_status_t status);

static void test_refused_record_never_readopts_legacy(void)
{
    TEST_SECTION("F1: refused (newer) saved_nets record + surviving legacy wifi_cfg: legacy is never adopted or erased");
    seed_legacy_default_wifi();
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, WIFI_NVS_PARTITION) == HAL_OK, "open wifi_nvs");
    TEST_CHECK(hal_kv_set_u8(&h, NVS_KEY_MODE, 1) == HAL_OK, "user-chosen mode (differs from legacy 0)");
    saved_nets_blob_t b;
    memset(&b, 0, sizeof(b));
    b.version = SAVED_NETS_VERSION + 1;
    b.count = 1;
    TEST_CHECK(hal_kv_set_blob(&h, NVS_KEY_SAVED_NETS, &b, sizeof(b)) == HAL_OK, "newer record");
    hal_kv_commit(&h);
    hal_kv_close(&h);
    for (int boot = 0; boot < 2; boot++) {
        boot_wifi_migration();
        TEST_CHECK(s_saved_nets_refused, "record stays refused");
        uint8_t mode = 99;
        TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_ONLY, WIFI_NVS_PARTITION) == HAL_OK, "reopen wifi_nvs");
        TEST_CHECK(hal_kv_get_u8(&h, NVS_KEY_MODE, &mode) == HAL_OK && mode == 1, "wifi_nvs mode not overwritten by legacy");
        hal_kv_close(&h);
        char ssid[40];
        size_t len = sizeof(ssid);
        TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_ONLY, NULL) == HAL_OK, "legacy namespace survives");
        TEST_CHECK(hal_kv_get_str(&h, NVS_KEY_SSID, ssid, &len) == HAL_OK && strcmp(ssid, "oldnet") == 0,
                   "legacy ssid not erased");
        hal_kv_close(&h);
    }
    memset(&s_legacy_single, 0, sizeof(s_legacy_single));
    s_saved_nets_refused = false;
}

static void test_transient_read_error_is_retried_and_hint(void)
{
    TEST_SECTION("F3: a transient open error is retried before latching refused; refused exposes a recovery hint");
    saved_nets_blob_t b;
    memset(&b, 0, sizeof(b));
    b.version = SAVED_NETS_VERSION;
    b.count = 1;
    strcpy(b.nets[0].ssid, "home");
    put_raw_saved_nets(&b, sizeof(b));
    reset_state();
    TEST_CHECK(fake_kv_script_next_open_status(NVS_NAMESPACE, HAL_IO), "script one open failure");
    saved_nets_blob_t rb;
    uint64_t t0_ms = hal_time_now_ms();
    TEST_CHECK(nvs_load_saved_nets_from(WIFI_NVS_PARTITION, &rb) == ESP_OK && rb.count == 1 &&
                   strcmp(rb.nets[0].ssid, "home") == 0,
               "load succeeded on retry");
    TEST_CHECK(hal_time_now_ms() - t0_ms >= 20, "INFO-3: a delay separates the retry from the failed read");
    TEST_CHECK(!s_saved_nets_refused, "transient error did not latch refused");
    TEST_CHECK(wifi_prov_saved_nets_recovery_hint() == NULL, "no hint when healthy");
    b.version = SAVED_NETS_VERSION + 1;
    put_raw_saved_nets(&b, sizeof(b));
    nvs_load_saved_nets_from(WIFI_NVS_PARTITION, &rb);
    TEST_CHECK(s_saved_nets_refused, "newer record refused (not retried into success)");
    const char *hint = wifi_prov_saved_nets_recovery_hint();
    TEST_CHECK(hint && strstr(hint, "factory reset") && strstr(hint, "wifi"), "hint names factory reset scope wifi");
    s_saved_nets_refused = false;
}

static void test_static_ip_problem_text(void)
{
    TEST_SECTION("F4: static IP problem names the specific rule");
    const char *nm = "255.255.255.0";
    TEST_CHECK(wifi_prov_static_ip_config_problem("192.168.1.50", nm, "192.168.1.1") == NULL, "valid -> NULL");
    const char *p = wifi_prov_static_ip_config_problem("192.168.1.50", nm, "192.168.2.1");
    TEST_CHECK(p && strstr(p, "gateway is outside"), "off-subnet gateway");
    p = wifi_prov_static_ip_config_problem("192.168.1.50", "255.255.255.255", "192.168.1.1");
    TEST_CHECK(p && strstr(p, "/31"), "/32 mask");
    p = wifi_prov_static_ip_config_problem("192.168.001.50", nm, "192.168.1.1");
    TEST_CHECK(p && strstr(p, "leading zeros"), "leading-zero octet");
    p = wifi_prov_static_ip_config_problem("192.168.1.50", "255.0.255.0", "192.168.1.1");
    TEST_CHECK(p && strstr(p, "contiguous"), "non-contiguous mask");
    p = wifi_prov_static_ip_config_problem("192.168.1.255", nm, "192.168.1.1");
    TEST_CHECK(p && strstr(p, "ip is not a usable"), "broadcast ip");
    p = wifi_prov_static_ip_config_problem("192.168.1.50", nm, "192.168.1.50");
    TEST_CHECK(p && strstr(p, "must differ"), "gateway equals ip");
    p = wifi_prov_static_ip_config_problem("192.168.1.50", nm, "192.168.1.255");
    TEST_CHECK(p && strstr(p, "gateway is not a usable"), "broadcast gateway");
}

// ======================= R2-D: wifi_prov_api.c command bodies =======================

static void r2d_seed_nets(int n)
{
    reset_state();
    for (int i = 0; i < n; i++) {
        snprintf(s_wifi.saved_nets.nets[i].ssid, sizeof(s_wifi.saved_nets.nets[i].ssid), "net%d", i);
        snprintf(s_wifi.saved_nets.nets[i].password, sizeof(s_wifi.saved_nets.nets[i].password), "pw%d-xxxxxxxx", i);
    }
    s_wifi.saved_nets.count = (uint8_t)n;
}

static void test_r2d_add_network_upsert_full_and_persist(void)
{
    TEST_SECTION("R2-D do_add_network: upsert, full-list refusal, AP->HOME, cache refresh, NVS persistence");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition(WIFI_NVS_PARTITION) == HAL_OK, "setup: init wifi_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default partition");
    reset_state();
    bool join = false;
    TEST_CHECK(do_add_network("alpha", "passwordA1", &join) == ESP_OK && join, "first add ok, join requested");
    TEST_CHECK(s_wifi.saved_nets.count == 1, "the very first network is stored at once (nothing to protect)");
    test_set_attempt("alpha", "passwordA1");
    wifi_prov_commit_pending();
    TEST_CHECK(do_add_network("beta", "passwordB1", &join) == ESP_OK, "second add ok");
    TEST_CHECK(s_wifi.saved_nets.count == 1 && s_wifi.pending_valid, "a NEW name waits in the pending slot while other networks are saved");
    test_set_attempt("beta", "passwordB1");
    wifi_prov_commit_pending();
    TEST_CHECK(s_wifi.saved_nets.count == 2, "two saved once the association happened");
    TEST_CHECK(strcmp(s_wifi.saved_nets.nets[1].ssid, "beta") == 0 && strcmp(s_wifi.saved_nets.nets[1].password, "passwordB1") == 0,
               "beta stored with its password");
    /* AUDIT5 MEDIUM-1: this test used to pin "alpha password replaced in place" -- the overwrite BEFORE any join
     * had proved the new password, which let one typo destroy the working credentials and strand the board on its
     * fallback AP. The wanted behaviour: a new password for a stored SSID waits in the RAM-only pending slot;
     * the stored (NVS) password changes only when the join with it succeeded (GOT_IP). */
    TEST_CHECK(do_add_network("alpha", "newpassA2", &join) == ESP_OK && join, "re-adding a stored SSID with a new password is accepted");
    TEST_CHECK(s_wifi.saved_nets.count == 2, "upsert does not grow the list");
    TEST_CHECK(strcmp(s_wifi.saved_nets.nets[0].password, "passwordA1") == 0, "alpha's STORED password is still the working one");
    TEST_CHECK(s_wifi.pending_valid && strcmp(s_wifi.pending_ssid, "alpha") == 0 && strcmp(s_wifi.pending_password, "newpassA2") == 0,
               "the new password waits in the pending slot");
    TEST_CHECK(strcmp(s_wifi.saved_nets.nets[1].ssid, "beta") == 0, "beta untouched, order kept");
    TEST_CHECK(do_add_network("alpha", "shortpw99", &join) == ESP_OK && strcmp(s_wifi.pending_password, "shortpw99") == 0 &&
               strcmp(s_wifi.saved_nets.nets[0].password, "passwordA1") == 0, "a second submit replaces the pending one only");
    /* GOT_IP with exactly the pending credentials commits them */
    test_set_attempt("alpha", "shortpw99");
    wifi_prov_commit_pending();
    TEST_CHECK(!s_wifi.pending_valid && strcmp(s_wifi.saved_nets.nets[0].password, "shortpw99") == 0,
               "a join that landed makes the new password the stored one");
    wifi_prov_saved_network_t c[WIFI_PROV_MAX_SAVED_NETWORKS];
    size_t cn = 99;
    wifi_prov_get_saved_networks_cached(c, WIFI_PROV_MAX_SAVED_NETWORKS, &cn);
    TEST_CHECK(cn == 2 && strcmp(c[0].ssid, "alpha") == 0 && strcmp(c[1].ssid, "beta") == 0, "cache refreshed by the add");
    simulate_reboot_state();
    nvs_load_saved_nets();
    TEST_CHECK(s_wifi.saved_nets.count == 2, "after reboot two networks load");
    TEST_CHECK(strcmp(s_wifi.saved_nets.nets[0].ssid, "alpha") == 0 && strcmp(s_wifi.saved_nets.nets[0].password, "shortpw99") == 0,
               "persisted alpha carries the committed password");

    r2d_seed_nets(WIFI_PROV_MAX_SAVED_NETWORKS);
    s_wifi.state = WIFI_PROV_STATE_UNPROVISIONED;
    join = true;
    TEST_CHECK(do_add_network("overflow", "passwordZ9", &join) == ESP_ERR_NO_MEM, "full list refuses a new SSID with ESP_ERR_NO_MEM");
    TEST_CHECK(!join, "refusal asks for no join");
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_UNPROVISIONED, "refusal leaves state alone");
    TEST_CHECK(s_wifi.saved_nets.count == WIFI_PROV_MAX_SAVED_NETWORKS, "count unchanged");
    TEST_CHECK(strcmp(s_wifi.saved_nets.nets[0].ssid, "net0") == 0, "no entry evicted");
    TEST_CHECK(do_add_network("net3", "updatedpw3", &join) == ESP_OK && strcmp(s_wifi.pending_password, "updatedpw3") == 0,
               "an existing SSID in a full list can still be re-submitted (kept pending until the join proves it)");

    r2d_seed_nets(0);
    s_wifi.mode = WIFI_PROV_MODE_AP;
    TEST_CHECK(do_add_network("gamma", "passwordG1", &join) == ESP_OK, "add while in AP mode ok");
    TEST_CHECK(s_wifi.mode == WIFI_PROV_MODE_HOME, "AP mode switched to HOME");
}

// AUDIT5 MEDIUM-1: the whole life of a wrong password for the network the board is on.
static void test_new_password_never_replaces_the_working_one_before_a_join(void)
{
    TEST_SECTION("AUDIT5 MEDIUM-1: a typo'd password for the stored network: old one stays stored, the board goes back to it");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition(WIFI_NVS_PARTITION) == HAL_OK, "setup: init wifi_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default partition");
    reset_state();
    bool join = false;
    TEST_CHECK(do_add_network("home", "workingpw1", &join) == ESP_OK, "setup: home stored with the working password");
    wifi_prov_commit_pending(); /* not connected: no match, pending stays until a join */
    test_set_attempt("home", "workingpw1");
    wifi_prov_commit_pending();
    TEST_CHECK(!s_wifi.pending_valid, "setup: first join proven, nothing pending");
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    s_wifi.state = WIFI_PROV_STATE_CONNECTED;

    TEST_CHECK(do_add_network("home", "typo-typo", &join) == ESP_OK && join, "the typo is accepted for a try");
    start_sta_join(); /* what owner_task() runs after replying */
    TEST_CHECK(strcmp(s_wifi.att.ssid, "home") == 0 && strcmp(s_wifi.att.password, "typo-typo") == 0,
               "the join is tried with the new password (forced, not just the strongest saved network)");
    TEST_CHECK(strcmp(s_wifi.saved_nets.nets[0].password, "workingpw1") == 0, "STORED password untouched while the new one is tried");
    /* power loss here: the stored set is one complete, working set */
    simulate_reboot_state();
    nvs_load_saved_nets();
    TEST_CHECK(s_wifi.saved_nets.count == 1 && strcmp(s_wifi.saved_nets.nets[0].password, "workingpw1") == 0,
               "reboot between the submit and the result: the old password is what the board has");
    TEST_CHECK(!s_wifi.pending_valid, "the unproven password does not survive a reboot");

    /* the join does not land: the fallback timer fires */
    reset_state();
    s_wifi.saved_nets.count = 1;
    snprintf(s_wifi.saved_nets.nets[0].ssid, sizeof(s_wifi.saved_nets.nets[0].ssid), "home");
    snprintf(s_wifi.saved_nets.nets[0].password, sizeof(s_wifi.saved_nets.nets[0].password), "workingpw1");
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    TEST_CHECK(do_add_network("home", "typo-typo", &join) == ESP_OK, "again: typo submitted");
    start_sta_join();
    g_stub_wifi_mode = WIFI_MODE_STA;
    g_stub_ap_info_result = ESP_FAIL; /* not associated */
    g_stub_wifi_connect_calls = 0;
    do_ap_fallback_tick();
    TEST_CHECK(s_wifi.pending_valid && !s_wifi.pending_turn_new && s_wifi.join_note == WIFI_PROV_JOIN_NOTE_USING_OLD,
               "silence is no proof the new password is wrong: it stays pending, the stored one gets its turn");
    TEST_CHECK(strcmp(s_wifi.att.password, "workingpw1") == 0 && g_stub_wifi_connect_calls >= 1,
               "the board tries the stored credentials by itself and reconnects");
    TEST_CHECK(strcmp(s_wifi.saved_nets.nets[0].password, "workingpw1") == 0, "old credentials still stored");
    TEST_CHECK(s_wifi.state == WIFI_PROV_STATE_RECONNECTING && g_stub_wifi_mode == WIFI_MODE_APSTA,
               "then the fallback access point comes up as before");
    g_stub_ap_info_result = ESP_OK;

    /* a later rescan uses the stored set */
    start_sta_join();
    TEST_CHECK(strcmp(s_wifi.att.password, "workingpw1") == 0, "later joins use the stored password");

    /* success path: GOT_IP with the new password commits it */
    reset_state();
    s_wifi.saved_nets.count = 1;
    snprintf(s_wifi.saved_nets.nets[0].ssid, sizeof(s_wifi.saved_nets.nets[0].ssid), "home");
    snprintf(s_wifi.saved_nets.nets[0].password, sizeof(s_wifi.saved_nets.nets[0].password), "workingpw1");
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    TEST_CHECK(do_add_network("home", "changedpw2", &join) == ESP_OK, "router password really changed: submitted");
    start_sta_join();
    do_ev_got_ip();
    TEST_CHECK(!s_wifi.pending_valid && strcmp(s_wifi.saved_nets.nets[0].password, "changedpw2") == 0,
               "GOT_IP with the new password stores it");
    simulate_reboot_state();
    nvs_load_saved_nets();
    TEST_CHECK(strcmp(s_wifi.saved_nets.nets[0].password, "changedpw2") == 0, "and it survives a reboot");

    /* forgetting the network drops its pending */
    reset_state();
    r2d_seed_nets(2);
    TEST_CHECK(do_add_network("net0", "otherpw123", &join) == ESP_OK && s_wifi.pending_valid, "pending set");
    TEST_CHECK(do_forget_network("net0") == ESP_OK && !s_wifi.pending_valid, "forget drops the pending credentials too");
}

static void test_wpa_password_rule(void)
{
    TEST_SECTION("AUDIT5 MEDIUM-1: WPA passwords of 1 to 7 characters are refused, empty = open network");
    TEST_CHECK(wifi_prov_sta_password_arg_valid("", 0), "empty = open network");
    TEST_CHECK(!wifi_prov_sta_password_arg_valid("a", 1) && !wifi_prov_sta_password_arg_valid("1234567", 7), "1 and 7 characters refused");
    TEST_CHECK(wifi_prov_sta_password_arg_valid("12345678", 8), "8 characters ok");
    char p63[64], p64[65], p64h[65];
    memset(p63, 'a', 63);
    p63[63] = '\0';
    memset(p64, 'g', 64);
    p64[64] = '\0';
    memset(p64h, 'A', 64);
    p64h[64] = '\0';
    TEST_CHECK(wifi_prov_sta_password_arg_valid(p63, 63), "63 characters ok");
    TEST_CHECK(!wifi_prov_sta_password_arg_valid(p64, 64), "64 non-hex characters refused");
    TEST_CHECK(wifi_prov_sta_password_arg_valid(p64h, 64), "64 hex digits (raw key) ok");
    TEST_CHECK(!wifi_prov_sta_password_arg_valid("12345678\0x", 10), "embedded NUL refused");
    reset_state();
    s_wifi.started = true;
    TEST_CHECK(wifi_prov_add_network("home", 4, "short", 5) == ESP_ERR_INVALID_SIZE, "the API handler refuses a short password before anything is queued");
    TEST_CHECK(s_wifi.saved_nets.count == 0 && !s_wifi.pending_valid, "and changes nothing");
}

static void test_r2d_forget_network_compacts_and_persists(void)
{
    TEST_SECTION("R2-D do_forget_network: compaction order, zeroed tail, unknown SSID no-op, cache, persistence");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition(WIFI_NVS_PARTITION) == HAL_OK, "setup: init wifi_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default partition");
    r2d_seed_nets(4);
    wifi_prov_update_saved_nets_cache();
    TEST_CHECK(do_forget_network("nope") == ESP_OK && s_wifi.saved_nets.count == 4, "unknown SSID: ESP_OK, nothing removed");
    TEST_CHECK(do_forget_network("net1") == ESP_OK, "forget middle ok");
    TEST_CHECK(s_wifi.saved_nets.count == 3, "count drops by one");
    TEST_CHECK(strcmp(s_wifi.saved_nets.nets[0].ssid, "net0") == 0 && strcmp(s_wifi.saved_nets.nets[1].ssid, "net2") == 0 &&
               strcmp(s_wifi.saved_nets.nets[2].ssid, "net3") == 0, "later entries shifted down, order preserved");
    TEST_CHECK(strcmp(s_wifi.saved_nets.nets[1].password, "pw2-xxxxxxxx") == 0, "shifted entry keeps its own password");
    uint8_t zero[sizeof(s_wifi.saved_nets.nets[0])];
    memset(zero, 0, sizeof(zero));
    TEST_CHECK(memcmp(&s_wifi.saved_nets.nets[3], zero, sizeof(zero)) == 0, "vacated tail slot is zeroed (no stale password)");
    wifi_prov_saved_network_t c[WIFI_PROV_MAX_SAVED_NETWORKS];
    size_t cn = 0;
    wifi_prov_get_saved_networks_cached(c, WIFI_PROV_MAX_SAVED_NETWORKS, &cn);
    TEST_CHECK(cn == 3 && strcmp(c[1].ssid, "net2") == 0, "cache follows the removal");
    simulate_reboot_state();
    nvs_load_saved_nets();
    TEST_CHECK(s_wifi.saved_nets.count == 3 && strcmp(s_wifi.saved_nets.nets[1].ssid, "net2") == 0, "removal persisted");
    TEST_CHECK(do_forget_network("net0") == ESP_OK && do_forget_network("net3") == ESP_OK, "forget first and last");
    TEST_CHECK(s_wifi.saved_nets.count == 1 && strcmp(s_wifi.saved_nets.nets[0].ssid, "net2") == 0, "one entry left, net2");
}

static void test_r2d_saved_networks_getters(void)
{
    TEST_SECTION("R2-D do_get_saved_networks and the cached reader: truncation, bad args");
    r2d_seed_nets(5);
    wifi_result_t r;
    memset(&r, 0, sizeof(r));
    TEST_CHECK(do_get_saved_networks(3, &r) == ESP_OK && r.saved_count == 3, "max_results 3 truncates to 3");
    TEST_CHECK(strcmp(r.saved[0].ssid, "net0") == 0 && strcmp(r.saved[2].ssid, "net2") == 0, "first three SSIDs in order");
    memset(&r, 0, sizeof(r));
    TEST_CHECK(do_get_saved_networks(100, &r) == ESP_OK && r.saved_count == 5, "large max returns the whole list");
    memset(&r, 0, sizeof(r));
    TEST_CHECK(do_get_saved_networks(0, &r) == ESP_OK && r.saved_count == 0, "max_results 0 returns none");

    r2d_seed_nets(5);
    wifi_prov_update_saved_nets_cache();
    wifi_prov_saved_network_t out[8];
    size_t n = 77;
    wifi_prov_get_saved_networks_cached(out, 2, &n);
    TEST_CHECK(n == 2 && strcmp(out[1].ssid, "net1") == 0, "cached reader truncates to max_results");
    n = 77;
    wifi_prov_get_saved_networks_cached(NULL, 4, &n);
    TEST_CHECK(n == 0, "NULL out gives count 0");
    n = 77;
    wifi_prov_get_saved_networks_cached(out, 0, &n);
    TEST_CHECK(n == 0, "max_results 0 gives count 0");
    s_wifi.saved_nets.count = 1;
    n = 0;
    wifi_prov_get_saved_networks_cached(out, 8, &n);
    TEST_CHECK(n == 5, "cache stays at the last published snapshot");
    wifi_prov_update_saved_nets_cache();
    wifi_prov_get_saved_networks_cached(out, 8, &n);
    TEST_CHECK(n == 1, "update republishes");

    reset_state();
    size_t cnt = 5;
    TEST_CHECK(wifi_prov_get_saved_networks(NULL, 4, &cnt) == ESP_ERR_INVALID_ARG, "NULL out refused");
    TEST_CHECK(wifi_prov_get_saved_networks(out, 0, &cnt) == ESP_ERR_INVALID_ARG, "max 0 refused");
    TEST_CHECK(wifi_prov_get_saved_networks(out, 4, NULL) == ESP_ERR_INVALID_ARG, "NULL count refused");
    TEST_CHECK(wifi_prov_get_saved_networks(out, 4, &cnt) == ESP_ERR_INVALID_STATE && cnt == 0, "not started: INVALID_STATE, count zeroed");
    s_wifi.started = true;
    TEST_CHECK(wifi_prov_get_saved_networks(out, 4, &cnt) == ESP_ERR_TIMEOUT && cnt == 0, "started but owner never replies: TIMEOUT");
}

static void test_r2d_simple_getters(void)
{
    TEST_SECTION("R2-D direct-read getters: connected, pending teardown, ip mode, rssi, AP clients");
    reset_state();
    TEST_CHECK(!wifi_prov_is_sta_connected(), "not connected by default");
    s_wifi.state = WIFI_PROV_STATE_CONNECTED;
    TEST_CHECK(wifi_prov_is_sta_connected(), "CONNECTED reports true");
    s_wifi.state = WIFI_PROV_STATE_CONNECTING;
    TEST_CHECK(!wifi_prov_is_sta_connected(), "CONNECTING is not connected");
    TEST_CHECK(!wifi_prov_get_ap_pending_teardown(), "no pending teardown by default");
    s_wifi.ap_pending_teardown = true;
    TEST_CHECK(wifi_prov_get_ap_pending_teardown(), "pending teardown reported");
    s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
    strcpy(s_wifi.static_ip, "10.1.2.3");
    strcpy(s_wifi.static_netmask, "255.255.0.0");
    strcpy(s_wifi.static_gateway, "10.1.0.1");
    strcpy(s_wifi.static_dns, "9.9.9.9");
    strcpy(s_wifi.static_dns2, "8.8.4.4");
    TEST_CHECK(wifi_prov_get_ip_mode() == WIFI_PROV_IP_MODE_STATIC, "ip mode static");
    TEST_CHECK(strcmp(wifi_prov_get_static_ip(), "10.1.2.3") == 0 && strcmp(wifi_prov_get_static_netmask(), "255.255.0.0") == 0 &&
               strcmp(wifi_prov_get_static_gateway(), "10.1.0.1") == 0 && strcmp(wifi_prov_get_static_dns(), "9.9.9.9") == 0 &&
               strcmp(wifi_prov_get_static_dns2(), "8.8.4.4") == 0, "static strings returned verbatim");
}

static void test_r2d_sta_ip_cache(void)
{
    TEST_SECTION("R2-D STA ip cache");
    char ip[16], nm[16];
    wifi_prov_update_sta_ip_cache("192.168.1.20", "255.255.255.0");
    TEST_CHECK(wifi_prov_get_cached_sta_ip_netmask(ip, sizeof(ip), nm, sizeof(nm)) == ESP_OK &&
               strcmp(ip, "192.168.1.20") == 0 && strcmp(nm, "255.255.255.0") == 0, "cache round trip");
    TEST_CHECK(wifi_prov_get_cached_sta_ip_netmask(NULL, 16, nm, 16) == ESP_ERR_INVALID_ARG, "NULL ip refused");
    TEST_CHECK(wifi_prov_get_cached_sta_ip_netmask(ip, 0, nm, 16) == ESP_ERR_INVALID_ARG, "ip cap 0 refused");
    TEST_CHECK(wifi_prov_get_cached_sta_ip_netmask(ip, 16, NULL, 16) == ESP_ERR_INVALID_ARG, "NULL netmask refused");
    TEST_CHECK(wifi_prov_get_cached_sta_ip_netmask(ip, 16, nm, 0) == ESP_ERR_INVALID_ARG, "netmask cap 0 refused");
    wifi_prov_update_sta_ip_cache(NULL, NULL);
    TEST_CHECK(wifi_prov_get_cached_sta_ip_netmask(ip, sizeof(ip), nm, sizeof(nm)) == ESP_OK && ip[0] == '\0' && nm[0] == '\0',
               "NULL update clears the cache");
}

static void r2d_set_rec(int i, const char *ssid, int8_t rssi, wifi_auth_mode_t auth)
{
    memset(&g_r2d_scan_recs[i], 0, sizeof(g_r2d_scan_recs[i]));
    strncpy((char *)g_r2d_scan_recs[i].ssid, ssid, sizeof(g_r2d_scan_recs[i].ssid) - 1);
    g_r2d_scan_recs[i].rssi = rssi;
    g_r2d_scan_recs[i].authmode = auth;
}

static void test_r2d_do_scan(void)
{
    TEST_SECTION("R2-D do_scan: AP-mode refusal, STA bring-up, result mapping and caps");
    wifi_prov_scan_result_t res[30];
    size_t n = 99;
    reset_state();
    g_r2d_scan_start_calls = 0;
    g_r2d_scan_n = 0;
    g_r2d_scan_start_rc = ESP_OK;
    g_r2d_scan_recs_rc = ESP_OK;
    s_wifi.mode = WIFI_PROV_MODE_AP;
    TEST_CHECK(do_scan(res, 30, &n) == ESP_ERR_NOT_SUPPORTED && n == 0 && g_r2d_scan_start_calls == 0,
               "AP mode: refused, no scan started");
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    g_stub_wifi_mode = WIFI_MODE_AP;
    TEST_CHECK(do_scan(res, 30, &n) == ESP_OK && n == 0, "AP-only radio, zero results");
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_APSTA, "AP-only radio brought up to APSTA first");
    TEST_CHECK(g_r2d_scan_start_calls == 1, "scan started once");

    g_stub_wifi_mode = WIFI_MODE_STA;
    r2d_set_rec(0, "OpenNet", -40, WIFI_AUTH_OPEN);
    r2d_set_rec(1, "SecureNet", -72, (wifi_auth_mode_t)3);
    g_r2d_scan_n = 2;
    TEST_CHECK(do_scan(res, 30, &n) == ESP_OK && n == 2, "two results");
    TEST_CHECK(g_stub_wifi_mode == WIFI_MODE_STA, "STA radio mode untouched");
    TEST_CHECK(strcmp(res[0].ssid, "OpenNet") == 0 && res[0].rssi == -40 && !res[0].secure, "open network: secure=false");
    TEST_CHECK(strcmp(res[1].ssid, "SecureNet") == 0 && res[1].rssi == -72 && res[1].secure, "protected network: secure=true");

    TEST_CHECK(do_scan(res, 1, &n) == ESP_OK && n == 1 && strcmp(res[0].ssid, "OpenNet") == 0, "max_results 1 truncates");
    TEST_CHECK(g_r2d_last_fetch_request == 1, "driver asked for only max_results records");

    for (int i = 0; i < 25; i++) {
        char nm[16];
        snprintf(nm, sizeof(nm), "N%02d", i);
        r2d_set_rec(i, nm, (int8_t)(-30 - i), WIFI_AUTH_OPEN);
    }
    g_r2d_scan_n = 25;
    TEST_CHECK(do_scan(res, 30, &n) == ESP_OK && n == 20, "internal record buffer caps at 20");
    TEST_CHECK(g_r2d_last_fetch_request == 20 && strcmp(res[19].ssid, "N19") == 0, "20th record is the last returned");

    g_r2d_scan_start_rc = ESP_ERR_INVALID_STATE;
    n = 99;
    TEST_CHECK(do_scan(res, 30, &n) == ESP_ERR_INVALID_STATE && n == 0, "scan_start failure propagates");
    g_r2d_scan_start_rc = ESP_OK;
    g_r2d_scan_recs_rc = ESP_FAIL;
    TEST_CHECK(do_scan(res, 30, &n) == ESP_FAIL && n == 0, "get_ap_records failure propagates, nothing reported");
    g_r2d_scan_recs_rc = ESP_OK;
    g_r2d_scan_n = 0;
}

// ======================= AUDIT5FIX-R1: the Wi-Fi page, end to end through the driver stand-in =======================
// Every test below drives the state machine only through the doors the device has: a command through
// owner_dispatch(), timers, and driver events through on_wifi_event()/on_ip_event() and the queue. Nothing calls
// do_ev_got_ip() by hand.

static uint32_t rv_static_ip(void) { return (g_net.on && s_wifi.ip_mode == WIFI_PROV_IP_MODE_STATIC) ? 0x3201A8C0u : 0; }
static void net_post_disc(int reason)
{
    wifi_event_sta_disconnected_t d;
    memset(&d, 0, sizeof(d));
    d.reason = (uint8_t)reason;
    on_wifi_event(NULL, WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &d);
}
static void net_deliver_disc(void)
{
    g_net.disc_pending = false;
    g_net.disc_tag_no = s_wifi.att.no; // post_event_arg() copies the number current now
    g_net.disc_delivered++;
    net_post_disc(g_net.disc_reason);
}
static void net_post_gotip(void)
{
    if (g_net.drop_next_gotip) { g_net.drop_next_gotip = false; return; } // the owner queue was full
    on_ip_event(NULL, IP_EVENT, IP_EVENT_STA_GOT_IP, NULL);
}
static void net_pump(void)
{
    wifi_cmd_t c;
    int guard = 0;
    while (xQueueReceive(s_wifi_cmd_queue, &c, 0) == pdTRUE && guard++ < 1000) {
        owner_dispatch(&c);
    }
    if (g_net.disc_pending) { // the event loop runs on its own: a late event arrives whatever the owner did meanwhile
        net_deliver_disc();
        while (xQueueReceive(s_wifi_cmd_queue, &c, 0) == pdTRUE && guard++ < 1000) owner_dispatch(&c);
    }
}
static int net_router(const char *ssid, const char *pw, int8_t rssi)
{
    net_router_t *r = &g_net.r[g_net.nr];
    snprintf(r->ssid, sizeof(r->ssid), "%s", ssid);
    snprintf(r->pw, sizeof(r->pw), "%s", pw);
    r->up = true; r->rssi = rssi;
    return g_net.nr++;
}
static void net_resolve_attempt(void)
{
    g_net.att = false;
    g_stub_ap_info_result = ESP_FAIL;
    int idx = -1;
    for (int i = 0; i < g_net.nr; i++) {
        if (g_net.r[i].up && strcmp(g_net.r[i].ssid, g_net.att_ssid) == 0) idx = i;
    }
    if (idx < 0) { net_post_disc(WIFI_REASON_NO_AP_FOUND); return; }
    if (strcmp(g_net.r[idx].pw, g_net.att_pw) != 0) {
        if (!g_net.r[idx].silent) net_post_disc(g_net.r[idx].bad_reason ? g_net.r[idx].bad_reason : WIFI_REASON_AUTH_FAIL);
        else g_net.att = false; // nothing ever comes back
        return;
    }
    if (g_net.transient > 0) { g_net.transient--; net_post_disc(g_net.transient_reason ? g_net.transient_reason : WIFI_REASON_HANDSHAKE_TIMEOUT); return; }
    g_net.linked = idx;
    g_stub_ap_info_result = ESP_OK;
    if (g_net.dhcp_s > 0) { g_net.ip_due = g_net.now + g_net.dhcp_s; return; }
    g_stub_netif_ip_addr = 0x3201A8C0u;
    net_post_gotip();
}
// One second of the world: the in-flight try ends, the 60 s one-shot fires, the 30 s rescan fires; then the owner
// task drains its queue.
static void net_advance(int seconds)
{
    for (int s = 0; s < seconds; s++) {
        g_net.now++;
        if (g_net.disc_pending) net_deliver_disc();
        if (g_net.att && g_net.now >= g_net.att_due - 2) { // RV: the bss is set at the start of auth, before the handshake
            for (int i = 0; i < g_net.nr; i++)
                if (g_net.r[i].up && strcmp(g_net.r[i].ssid, g_net.att_ssid) == 0) g_stub_ap_info_result = ESP_OK;
        }
        if (g_net.linked < 0) g_net.ip_due = 0;
        if (g_net.ip_due && g_net.now >= g_net.ip_due) { g_net.ip_due = 0; g_stub_netif_ip_addr = 0x3201A8C0u; net_post_gotip(); }
        if (g_net.att && g_net.now >= g_net.att_due) net_resolve_attempt();
        net_pump();
        if (g_net.timer_armed && g_net.now >= g_net.timer_due) {
            g_net.timer_armed = false;
            ap_fallback_timer_cb(NULL);
            net_pump();
        }
        if (g_net.now % 30 == 0) { rescan_timer_cb(NULL); net_pump(); }
    }
}
static void net_router_set_up(int idx, bool up)
{
    g_net.r[idx].up = up;
    if (!up && g_net.linked == idx) { net_unlink(); net_post_disc(WIFI_REASON_BEACON_TIMEOUT); net_pump(); }
}
static void net_clear_wifi_world(void)
{
    memset(&g_net, 0, sizeof(g_net));
    g_net.on = true;
    g_net.linked = -1;
    g_stub_queue_ring_enabled = 1;
    g_stub_queue_ring_capacity = 64;
    g_stub_queue_ring_count = g_stub_queue_ring_head = 0;
    g_stub_queue_item_size = sizeof(wifi_cmd_t);
}
// A fresh boot, exactly the branch wifi_prov_start() takes with saved networks: first saved entry, APSTA, the 60 s
// timer, connect (what the STA_START event does on the device).
static void net_boot(void)
{
    simulate_reboot_state();
    s_wifi.ap_fallback_timer = (esp_timer_handle_t)1;
    s_wifi.sta_netif = (esp_netif_t *)1;
    s_wifi_cmd_queue = (QueueHandle_t)1;
    g_net.linked = -1; g_net.att = false; g_net.timer_armed = false;
    g_stub_queue_ring_count = g_stub_queue_ring_head = 0;
    g_stub_ap_info_result = ESP_FAIL;
    g_stub_netif_ip_addr = 0;
    bool found = false;
    (void)wifi_prov_nvs_load_from(WIFI_NVS_PARTITION, &found); // ip setup, history: what the board keeps across a reboot
    nvs_load_saved_nets();
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    if (s_wifi.saved_nets.count > 0) {
        s_wifi.state = WIFI_PROV_STATE_CONNECTING;
        g_stub_wifi_mode = WIFI_MODE_APSTA;
        wifi_prov_boot_attempt(); // what wifi_prov_start() does: the record names what the driver was given
        start_ap_fallback_timer();
        on_wifi_event(NULL, WIFI_EVENT, WIFI_EVENT_STA_START, NULL); // the driver started: STA_START reaches the owner task
        net_pump();
    }
}
static void net_setup_one(const char *ssid, const char *pw, bool static_ip)
{
    fake_kv_reset_all();
    hal_kv_init_partition(WIFI_NVS_PARTITION);
    hal_kv_init_partition(NULL);
    reset_state();
    net_clear_wifi_world();
    s_wifi.mode = WIFI_PROV_MODE_HOME;
    s_wifi.saved_nets.count = 1;
    snprintf(s_wifi.saved_nets.nets[0].ssid, sizeof(s_wifi.saved_nets.nets[0].ssid), "%s", ssid);
    snprintf(s_wifi.saved_nets.nets[0].password, sizeof(s_wifi.saved_nets.nets[0].password), "%s", pw);
    TEST_CHECK(nvs_save_saved_nets() == ESP_OK, "setup: stored set written");
    if (static_ip) {
        s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
        strcpy(s_wifi.static_ip, "192.168.1.50"); strcpy(s_wifi.static_netmask, "255.255.255.0");
        strcpy(s_wifi.static_gateway, "192.168.1.1");
    }
}
static void net_static_keep(bool static_ip)
{
    if (static_ip) {
        s_wifi.ip_mode = WIFI_PROV_IP_MODE_STATIC;
        strcpy(s_wifi.static_ip, "192.168.1.50"); strcpy(s_wifi.static_netmask, "255.255.255.0");
        strcpy(s_wifi.static_gateway, "192.168.1.1");
        s_wifi.static_ip_confirmed = true;
    }
}
// The operator submits the Wi-Fi form: the command reaches the owner task, which replies and then joins.
static void net_submit(const char *ssid, const char *pw)
{
    wifi_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.type = CMD_ADD_NETWORK;
    c.slot_idx = -1;
    snprintf(c.args.add_network.ssid, sizeof(c.args.add_network.ssid), "%s", ssid);
    snprintf(c.args.add_network.password, sizeof(c.args.add_network.password), "%s", pw);
    TEST_CHECK(xQueueSend(s_wifi_cmd_queue, &c, 0) == pdTRUE, "submit queued");
    net_pump();
}
static void net_set_mode(wifi_prov_mode_t m)
{
    wifi_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.type = CMD_SET_MODE;
    c.slot_idx = -1;
    c.args.set_mode.mode = m; if (m == WIFI_PROV_MODE_AP) { g_net.att = false; net_unlink(); } // the driver stops the station
    xQueueSend(s_wifi_cmd_queue, &c, 0);
    net_pump();
}
static const char *net_stored_pw(const char *ssid)
{
    for (uint8_t i = 0; i < s_wifi.saved_nets.count; i++) {
        if (strcmp(s_wifi.saved_nets.nets[i].ssid, ssid) == 0) return s_wifi.saved_nets.nets[i].password;
    }
    return NULL;
}
static bool net_nvs_has(const char *ssid, const char *pw)
{
    // what a reboot at this instant would load
    saved_nets_blob_t keep = s_wifi.saved_nets;
    bool refused = s_saved_nets_refused;
    memset(&s_wifi.saved_nets, 0, sizeof(s_wifi.saved_nets));
    nvs_load_saved_nets();
    bool ok = false;
    for (uint8_t i = 0; i < s_wifi.saved_nets.count; i++) {
        if (strcmp(s_wifi.saved_nets.nets[i].ssid, ssid) == 0 && strcmp(s_wifi.saved_nets.nets[i].password, pw) == 0) ok = true;
    }
    s_wifi.saved_nets = keep;
    s_saved_nets_refused = refused;
    return ok;
}
static bool net_connected_on(const char *ssid)
{
    return s_wifi.state == WIFI_PROV_STATE_CONNECTED && g_net.linked >= 0 && strcmp(g_net.r[g_net.linked].ssid, ssid) == 0;
}
static void net_end(void)
{
    g_net.on = false;
    g_stub_queue_ring_enabled = 0;
    g_stub_ap_info_result = ESP_OK;
    g_stub_netif_ip_addr = 0;
    g_r2d_scan_n = 0;
    reset_state();
}

// Wrong password typed for the network the board is on. Both IP modes: a static IP re-applied on a live link posts
// GOT_IP in the real stack, which used to store the typo over the working password.
static void net_wrong_password_while_connected(bool static_ip)
{
    TEST_SECTION(static_ip ? "AUDIT5FIX H1: typo for the network the board is on (static IP): old link dropped, typo never stored, board back on its network"
                           : "AUDIT5FIX H1: typo for the network the board is on (DHCP): the new password is really tried, then rejected, board back on its network");
    net_setup_one("home", "workingpw1", static_ip);
    int home = net_router("home", "workingpw1", -55);
    net_boot();
    net_static_keep(static_ip);
    net_advance(10);
    TEST_CHECK(net_connected_on("home"), "setup: joined and connected");
    int noop0 = g_net.noop_connects;
    net_submit("home", "typo-typo");
    TEST_CHECK(g_net.disconnects >= 1, "the working link is dropped so that the new password can be tried");
    TEST_CHECK(g_net.linked < 0 && s_wifi.state != WIFI_PROV_STATE_CONNECTED, "right after the submit the page does not say connected");
    TEST_CHECK(strcmp(net_stored_pw("home"), "workingpw1") == 0 && net_nvs_has("home", "workingpw1"), "stored password untouched at the submit");
    bool stored_typo = false;
    for (int t = 0; t < 40; t++) {
        net_advance(1);
        if (net_nvs_has("home", "typo-typo") || strcmp(net_stored_pw("home"), "typo-typo") == 0) stored_typo = true;
        if (s_wifi.state == WIFI_PROV_STATE_CONNECTED && s_wifi.pending_valid) {
            TEST_CHECK(false, "connected while the new password is still unproven");
        }
    }
    TEST_CHECK(!stored_typo, "the typo is never stored, in RAM or in flash, at any second of the change");
    TEST_CHECK(g_net.noop_connects == noop0, "no connect was swallowed by a live link");
    TEST_CHECK(net_connected_on("home") && !s_wifi.pending_valid, "after the rejection the board is back on its network with the old password");
    TEST_CHECK(s_wifi.join_note == WIFI_PROV_JOIN_NOTE_REJECTED, "the page is told the router refused the new password");
    net_boot(); net_static_keep(static_ip);
    net_advance(10);
    TEST_CHECK(net_connected_on("home"), "a reboot afterwards joins with the old password");
    (void)home;
    net_end();
}

static void net_power_loss_at_every_step(void)
{
    TEST_SECTION("AUDIT5FIX: power loss at each step of a password change leaves the working password");
    for (int step = 0; step < 4; step++) {
        net_setup_one("home", "workingpw1", false);
        net_router("home", "workingpw1", -55);
        net_boot();
        net_advance(10);
        net_submit("home", "typo-typo");
        // step 0: right after the submit; 1: the try in flight; 2: rejected; 3: back on the old network
        net_advance(step == 0 ? 0 : step == 1 ? 1 : step == 2 ? 4 : 12);
        net_boot();
        net_advance(10);
        TEST_CHECK(net_connected_on("home") && strcmp(net_stored_pw("home"), "workingpw1") == 0 && !s_wifi.pending_valid,
                   "reboot at this step: the old password is what the board has and it joins");
        net_end();
    }
}

static void net_right_new_password(bool static_ip)
{
    TEST_SECTION(static_ip ? "AUDIT5FIX: router password really changed (static IP): the new one joins and is stored only then"
                           : "AUDIT5FIX: router password really changed (DHCP): the new one joins and is stored only then");
    net_setup_one("home", "workingpw1", static_ip);
    int home = net_router("home", "workingpw1", -55);
    net_boot(); net_static_keep(static_ip);
    net_advance(10);
    TEST_CHECK(net_connected_on("home"), "setup: connected");
    snprintf(g_net.r[home].pw, sizeof(g_net.r[home].pw), "%s", "changedpw2"); // the router now wants the new one
    net_submit("home", "changedpw2");
    TEST_CHECK(strcmp(net_stored_pw("home"), "workingpw1") == 0, "not stored at the submit");
    net_advance(10);
    TEST_CHECK(net_connected_on("home") && !s_wifi.pending_valid, "joined with the new password");
    TEST_CHECK(strcmp(net_stored_pw("home"), "changedpw2") == 0 && net_nvs_has("home", "changedpw2"), "stored in RAM and flash only after the association");
    TEST_CHECK(s_wifi.join_note == WIFI_PROV_JOIN_NOTE_NONE, "no note left over");
    net_boot(); net_static_keep(static_ip);
    net_advance(10);
    TEST_CHECK(net_connected_on("home"), "a reboot joins with the new password");
    net_end();
}

static void net_router_away_longer_than_the_timeout(void)
{
    TEST_SECTION("AUDIT5FIX M1: correct new password, router away for minutes: the new password is kept and joins when the router is back");
    net_setup_one("home", "workingpw1", false);
    int home = net_router("home", "workingpw1", -55);
    net_boot();
    net_advance(10);
    TEST_CHECK(net_connected_on("home"), "setup: connected");
    snprintf(g_net.r[home].pw, sizeof(g_net.r[home].pw), "%s", "newrouterpw");
    net_router_set_up(home, false);           // the router restarts with the new password
    net_advance(5);
    net_submit("home", "newrouterpw");
    net_advance(65);                          // past the 60 s window
    TEST_CHECK(s_wifi.pending_valid, "the new password is NOT discarded just because the router did not answer");
    TEST_CHECK(s_wifi.join_note == WIFI_PROV_JOIN_NOTE_USING_OLD || s_wifi.join_note == WIFI_PROV_JOIN_NOTE_TRYING_NEW,
               "the page says which one is in use and that the new one is not confirmed");
    bool tried_old = false, tried_new = false;
    for (int t = 0; t < 240; t++) {
        net_advance(1);
        if (strcmp(s_wifi.att.password, "workingpw1") == 0) tried_old = true;
        if (strcmp(s_wifi.att.password, "newrouterpw") == 0) tried_new = true;
    }
    TEST_CHECK(tried_old && tried_new, "the two credential sets alternate, so neither locks the board out");
    TEST_CHECK(strcmp(net_stored_pw("home"), "workingpw1") == 0, "still only the old one stored while the router is away");
    net_router_set_up(home, true);
    net_advance(150);
    TEST_CHECK(net_connected_on("home") && !s_wifi.pending_valid, "router back: joined");
    TEST_CHECK(strcmp(net_stored_pw("home"), "newrouterpw") == 0 && net_nvs_has("home", "newrouterpw"), "and the new password is stored then");
    net_end();
}

static void net_new_stronger_network_with_typo(void)
{
    TEST_SECTION("AUDIT5FIX M2: typo for a NEW network that is stronger than the working one: back on the last working network, never saved");
    net_setup_one("home", "workingpw1", false);
    net_router("home", "workingpw1", -70);       // weaker
    net_router("strong", "strongrealpw", -40);   // stronger
    net_boot();
    net_advance(10);
    TEST_CHECK(net_connected_on("home"), "setup: connected to home");
    net_submit("strong", "typo-typo");
    TEST_CHECK(s_wifi.saved_nets.count == 1 && net_nvs_has("home", "workingpw1"), "the new name is not saved by the submit");
    net_advance(20);
    TEST_CHECK(net_connected_on("home"), "after the rejection the board is on the last network that worked, although it is weaker");
    TEST_CHECK(s_wifi.saved_nets.count == 1 && !net_nvs_has("strong", "typo-typo"), "the typo network is not in the saved list");
    bool left_home = false;
    for (int t = 0; t < 600; t++) {                   // twenty rescans
        net_advance(1);
        if (!net_connected_on("home")) left_home = true;
    }
    TEST_CHECK(!left_home, "twenty rescans later it is still on home");
    // power loss right after the submit
    net_setup_one("home", "workingpw1", false);
    net_router("home", "workingpw1", -70);
    net_router("strong", "strongrealpw", -40);
    net_boot(); net_advance(10);
    net_submit("strong", "typo-typo");
    net_boot(); net_advance(10);
    TEST_CHECK(net_connected_on("home"), "reboot after the submit: home");
    // and the right password for it works, and is stored after the association
    net_submit("strong", "strongrealpw");
    net_advance(10);
    TEST_CHECK(net_connected_on("strong") && net_nvs_has("strong", "strongrealpw") && s_wifi.saved_nets.count == 2,
               "the correct password for the new network joins it and saves it");
    net_end();
}

static void net_hidden_second_network(void)
{
    TEST_SECTION("AUDIT5FIX M3: a saved hidden network (second in the list) takes its turn after a reboot");
    net_setup_one("home", "workingpw1", false);
    s_wifi.saved_nets.count = 2;
    snprintf(s_wifi.saved_nets.nets[1].ssid, sizeof(s_wifi.saved_nets.nets[1].ssid), "hiddenwifi");
    snprintf(s_wifi.saved_nets.nets[1].password, sizeof(s_wifi.saved_nets.nets[1].password), "hiddenpw12");
    nvs_save_saved_nets();
    int home = net_router("home", "workingpw1", -55);
    int hid = net_router("hiddenwifi", "hiddenpw12", -60);
    g_net.r[hid].hidden = true;
    net_router_set_up(home, false);       // the first network is away; a scan lists nothing saved
    net_boot();
    net_advance(200);
    TEST_CHECK(net_connected_on("hiddenwifi"), "the hidden network is reached by stepping through the saved list");
    net_end();
}

static void net_ap_mode_clears_pending(void)
{
    TEST_SECTION("AUDIT5FIX L2: switching to AP mode clears the pending credentials");
    net_setup_one("home", "workingpw1", false);
    net_router("home", "workingpw1", -55);
    net_boot(); net_advance(10);
    net_submit("home", "typo-typo");
    net_set_mode(WIFI_PROV_MODE_AP);
    TEST_CHECK(!s_wifi.pending_valid && s_wifi.pending_password[0] == '\0' && s_wifi.join_note == WIFI_PROV_JOIN_NOTE_NONE,
               "pending credentials are gone after the switch to AP mode");
    net_set_mode(WIFI_PROV_MODE_HOME);
    net_advance(20);
    TEST_CHECK(net_connected_on("home") && strcmp(s_wifi.att.password, "workingpw1") == 0, "back in home mode the old, working entry is used");
    net_end();
}

static void net_return_to_last_working_even_if_weaker(void)
{
    TEST_SECTION("AUDIT5FIX M2: after a failed trial the board returns to the last network that worked, not the strongest saved one");
    net_setup_one("home", "workingpw1", false);
    s_wifi.saved_nets.count = 2;
    snprintf(s_wifi.saved_nets.nets[1].ssid, sizeof(s_wifi.saved_nets.nets[1].ssid), "strong");
    snprintf(s_wifi.saved_nets.nets[1].password, sizeof(s_wifi.saved_nets.nets[1].password), "strongpw12");
    nvs_save_saved_nets();
    net_router("home", "workingpw1", -75);
    int st = net_router("strong", "strongpw12", -35);
    net_router("other", "otherrealpw", -50);
    net_router_set_up(st, false);       // so the board joins home at boot
    net_boot(); net_advance(10);
    TEST_CHECK(net_connected_on("home"), "setup: on home");
    net_router_set_up(st, true);        // a stronger saved network is now in range
    net_submit("other", "typo-typo");
    net_advance(20);
    TEST_CHECK(net_connected_on("home"), "typo for a third network rejected: back on home, the last network that worked, not on the stronger saved one");
    net_end();
}

static void net_commit_needs_association(void)
{
    TEST_SECTION("AUDIT5FIX H1: wifi_prov_commit_pending() itself refuses when the station is not associated");
    net_setup_one("home", "workingpw1", false);
    net_router("home", "workingpw1", -55);
    bool join;
    do_add_network("home", "typo-typo", &join);
    test_set_attempt("home", "typo-typo");
    g_stub_ap_info_result = ESP_FAIL;
    wifi_prov_commit_pending();
    TEST_CHECK(s_wifi.pending_valid && strcmp(net_stored_pw("home"), "workingpw1") == 0, "an IP event without an association stores nothing");
    net_end();
}

static void net_open_network(void)
{
    TEST_SECTION("AUDIT5FIX: a new open network (empty password) is tried, joined and only then stored");
    net_setup_one("home", "workingpw1", false);
    net_router("home", "workingpw1", -55);
    net_router("cafe", "", -50);
    net_boot(); net_advance(10);
    net_submit("cafe", "");
    TEST_CHECK(!net_nvs_has("cafe", ""), "not stored at the submit");
    net_advance(10);
    TEST_CHECK(net_connected_on("cafe") && net_nvs_has("cafe", "") && net_nvs_has("home", "workingpw1"), "joined; stored next to the old one");
    net_end();
}

static void net_silent_wrong_password_is_bounded(void)
{
    TEST_SECTION("AUDIT5FIX M1: a wrong password the router answers with silence: stored one takes over, and the trial is bounded");
    net_setup_one("home", "workingpw1", false);
    int home = net_router("home", "workingpw1", -55);
    net_boot(); net_advance(10);
    g_net.r[home].silent = true;
    // the old password still works on the router; the new one is silently ignored: make the router accept only the old
    net_submit("home", "typo-typo");
    net_advance(75);
    TEST_CHECK(net_connected_on("home") && !s_wifi.pending_valid, "the stored password gets its turn and the board is back on its network");
    TEST_CHECK(s_wifi.join_note == WIFI_PROV_JOIN_NOTE_KEPT_OLD, "the page says it is connected with the old password and the new one was not used");
    TEST_CHECK(strcmp(net_stored_pw("home"), "workingpw1") == 0, "typo never stored");
    // both dead for longer than the bound: dropped, with a plain note
    net_submit("home", "typo-typo");
    net_router_set_up(home, false);
    net_advance(60 * 32); // the 30 minutes count from the end of the 60 s join window, in 30 s ticks
    TEST_CHECK(!s_wifi.pending_valid && s_wifi.join_note == WIFI_PROV_JOIN_NOTE_GAVE_UP, "after 30 minutes without any association the new password is dropped and the page says so");
    TEST_CHECK(strcmp(net_stored_pw("home"), "workingpw1") == 0, "the old one is still what is stored");
    net_router_set_up(home, true);
    g_net.r[home].silent = false;
    net_advance(90);
    TEST_CHECK(net_connected_on("home"), "router back: the board joins by itself");
    net_end();
}

static void net_missed_ip_event(void)
{
    TEST_SECTION("AUDIT5FIX L1: a dropped GOT_IP event does not lose a proven new password");
    net_setup_one("home", "workingpw1", false);
    int home = net_router("home", "workingpw1", -55);
    net_boot(); net_advance(10);
    snprintf(g_net.r[home].pw, sizeof(g_net.r[home].pw), "%s", "changedpw2");
    g_net.drop_next_gotip = true;
    net_submit("home", "changedpw2");
    net_advance(25); // t=35: the first ground-truth repair is the 30 s rescan tick (the join window is 60 s on the device) and must itself commit
    TEST_CHECK(net_connected_on("home") && !s_wifi.pending_valid && strcmp(net_stored_pw("home"), "changedpw2") == 0 &&
               net_nvs_has("home", "changedpw2"), "the ground-truth check commits the proven password");
    net_end();
}


// ---------------- RV2 probes ----------------
static void rv_static_typo_mid_handshake(void)
{
    TEST_SECTION("RV-A: static IP, typo, the 30 s rescan falls into the handshake of the try: the typo must not be stored");
    int bad = 0;
    for (int off = 0; off < 30; off++) {
        net_setup_one("home", "workingpw1", true);
        net_router("home", "workingpw1", -55);
        net_boot(); net_static_keep(true);
        net_advance(10 + off);
        net_submit("home", "typo-typo");
        net_advance(25);
        if (net_nvs_has("home", "typo-typo")) bad++;
        net_end();
    }
    printf("RV-A: typo stored for %d of 30 submit times\n", bad);
    TEST_CHECK(bad == 0, "RV-A typo never stored");
}
static void rv_submit_while_connecting(void)
{
    TEST_SECTION("RV-B: router restarting, kiln already searching, operator enters the RIGHT new password");
    int lost = 0, rejected = 0;
    for (int off = 0; off < 12; off++) {
        net_setup_one("home", "workingpw1", false);
        int h = net_router("home", "workingpw1", -55);
        net_boot(); net_advance(10);
        net_router_set_up(h, false);
        net_advance(5 + off);
        net_submit("home", "newrouterpw");
        net_advance(4);
        snprintf(g_net.r[h].pw, 65, "newrouterpw");
        net_router_set_up(h, true);
        net_advance(20);
        if (s_wifi.join_note == WIFI_PROV_JOIN_NOTE_REJECTED) rejected++;
        net_advance(300);
        if (!net_connected_on("home")) lost++;
        net_end();
    }
    printf("RV-B: right password: 'rejected' shown %d of 12, kiln still offline after 5 min %d of 12\n", rejected, lost);
    TEST_CHECK(lost == 0 && rejected == 0, "RV-B right password joins");
    TEST_SECTION("RV-B2: same, but a TYPO and the router keeps the old password: typo must not be stored");
    int bad = 0;
    for (int off = 0; off < 12; off++) {
        net_setup_one("home", "workingpw1", false);
        int h = net_router("home", "workingpw1", -55);
        net_boot(); net_advance(10);
        net_router_set_up(h, false);
        net_advance(5 + off);
        net_submit("home", "typo-typo");
        net_advance(4);
        net_router_set_up(h, true);
        net_advance(20);
        if (net_nvs_has("home", "typo-typo")) bad++;
        net_end();
    }
    printf("RV-B2: typo stored %d of 12\n", bad);
    TEST_CHECK(bad == 0, "RV-B2 typo never stored");
}
static void rv_slow_dhcp(void)
{
    TEST_SECTION("RV-C: association at once, lease late (router still starting)");
    int bad = 0, dropped = 0;
    for (int d = 20; d < 60; d += 5) {
        net_setup_one("home", "workingpw1", false);
        int h = net_router("home", "workingpw1", -55);
        net_boot(); net_advance(10);
        net_router_set_up(h, false);
        net_submit("home", "typo-typo");
        net_advance(100);
        g_net.dhcp_s = d;
        net_router_set_up(h, true);
        net_advance(300);
        if (net_nvs_has("home", "typo-typo")) bad++;
        net_end();
        net_setup_one("home", "workingpw1", false);
        h = net_router("home", "workingpw1", -55);
        net_boot(); net_advance(10);
        snprintf(g_net.r[h].pw, 65, "newrouterpw");
        g_net.dhcp_s = d;
        net_router_set_up(h, false);
        net_submit("home", "newrouterpw");
        net_advance(30);
        net_router_set_up(h, true);
        net_advance(300);
        if (!net_nvs_has("home", "newrouterpw")) dropped++;
        net_end();
    }
    printf("RV-C: typo stored %d of 8 lease delays; right new password lost %d of 8\n", bad, dropped);
    TEST_CHECK(bad == 0, "RV-C typo never stored");
    TEST_CHECK(dropped == 0, "RV-C right password not lost");
}
static void rv_one_transient(void)
{
    TEST_SECTION("RV-D: router password changed, right new one entered, ONE handshake lost (weak signal)");
    net_setup_one("home", "workingpw1", false);
    int h = net_router("home", "workingpw1", -55);
    net_boot(); net_advance(10);
    snprintf(g_net.r[h].pw, 65, "newrouterpw");
    g_net.transient = 1;
    net_submit("home", "newrouterpw");
    net_advance(1800);
    TEST_CHECK(net_connected_on("home"), "RV-D one lost handshake does not lose the right password");
    net_end();
}
static void rv_first_setup_typo(void)
{
    TEST_SECTION("RV-E: first set-up: typo for a strong network, then a good weaker one; later reboot");
    net_setup_one("strong", "typo-typo", false); // what the first submission stores at once
    net_router("home", "workingpw1", -70);
    net_router("strong", "strongrealpw", -40);
    net_boot(); net_advance(10);
    net_submit("home", "workingpw1"); net_advance(15);
    TEST_CHECK(net_connected_on("home") && net_nvs_has("home", "workingpw1"), "setup: on home");
    net_boot(); net_advance(3600);
    TEST_CHECK(net_connected_on("home"), "RV-E one hour after a reboot the kiln is on the network that worked");
    net_end();
}
// ---------------- AUDIT5FIX-R2: structure checks ----------------
// M1: how long a real typo takes to be refused: three refusals in a row for the same new password. While the 60 s join
// window runs the board retries at once (about 15 s per try with a real router, 3 s in the stand-in); in AP fallback the
// pending password gets every second 30 s tick and one try each.
static void r2_typo_refusal_time(void)
{
    TEST_SECTION("R2 M1: a typo is refused at the third refusal in a row, not the first");
    net_setup_one("home", "workingpw1", false);
    int h = net_router("home", "workingpw1", -55);
    g_net.r[h].bad_reason = WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT;
    net_boot(); net_advance(10);
    int t0 = g_net.now;
    net_submit("home", "typo-typo");
    int t_refused = -1;
    for (int s = 0; s < 400 && t_refused < 0; s++) {
        net_advance(1);
        if (s_wifi.join_note == WIFI_PROV_JOIN_NOTE_REJECTED) t_refused = g_net.now - t0;
        TEST_CHECK(!net_nvs_has("home", "typo-typo") || s_wifi.join_note == WIFI_PROV_JOIN_NOTE_NONE, "typo never stored");
        if (s_wifi.pending_valid && s_wifi.pending_rejects == 1 && s_wifi.join_note == WIFI_PROV_JOIN_NOTE_REJECTED)
            TEST_CHECK(false, "one refusal must not discard the password");
    }
    printf("R2 M1: with the join window running, a refused typo shows the refusal after %d s (3 tries of 3 s here)\n", t_refused);
    TEST_CHECK(t_refused > 0 && t_refused < 60, "typo refused within the join window");
    net_advance(20);
    TEST_CHECK(net_connected_on("home") && strcmp(net_stored_pw("home"), "workingpw1") == 0, "the working network stays");
    net_end();

    // the typo is entered while the router is away; the join window (60 s) passes without a refusal (nobody
    // answers), the board is in AP fallback, and the router comes back: one try per second tick for the pending password
    net_setup_one("home", "workingpw1", false);
    h = net_router("home", "workingpw1", -55);
    g_net.r[h].bad_reason = WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT;
    net_boot(); net_advance(10);
    net_router_set_up(h, false);
    snprintf(g_net.r[h].pw, 65, "newrouterpw");
    net_submit("home", "typo-typo");
    net_advance(75);
    net_router_set_up(h, true);
    t0 = g_net.now;
    t_refused = -1;
    for (int s = 0; s < 900 && t_refused < 0; s++) {
        net_advance(1);
        if (s_wifi.join_note == WIFI_PROV_JOIN_NOTE_REJECTED) t_refused = g_net.now - t0;
    }
    printf("R2 M1: in AP fallback a refused typo shows the refusal after %d s\n", t_refused);
    TEST_CHECK(t_refused > 0 && t_refused <= 300, "typo refused within 5 min in AP fallback");
    net_end();
}

// Events of an earlier attempt decide nothing: a refusal and an IP event queued under the previous credentials
// arrive after the switch.
static void r2_old_attempt_events(void)
{
    TEST_SECTION("R2: events posted under an earlier attempt decide nothing");
    net_setup_one("home", "workingpw1", false);
    int h = net_router("home", "workingpw1", -55);
    net_boot(); net_advance(10);
    TEST_CHECK(net_connected_on("home"), "connected");
    uint16_t old_no = s_wifi.att.no;
    net_submit("home", "newrouterpw");
    TEST_CHECK(s_wifi.att.no != old_no && s_wifi.att.src == WIFI_ATT_PENDING, "the submission started a new attempt on the pending credentials");
    for (int i = 0; i < 5; i++) {
        wifi_cmd_t c;
        memset(&c, 0, sizeof(c));
        c.type = CMD_EV_STA_DISCONNECTED; c.slot_idx = -1; c.event_arg = WIFI_REASON_AUTH_FAIL; c.att_no = old_no;
        owner_dispatch(&c);
    }
    TEST_CHECK(s_wifi.pending_valid && s_wifi.pending_rejects == 0, "five late refusals of the previous attempt did not count against the new password");
    wifi_cmd_t g;
    memset(&g, 0, sizeof(g));
    g.type = CMD_EV_GOT_IP; g.slot_idx = -1; g.att_no = old_no;
    owner_dispatch(&g);
    TEST_CHECK(s_wifi.pending_valid && !net_nvs_has("home", "newrouterpw"), "a late IP event of the previous attempt stores nothing");
    (void)h;
    net_end();
}

// The driver keeps refusing a change: the record must go on naming what the driver really uses, and nothing is stored.
static void r2_driver_refuses_change(void)
{
    TEST_SECTION("R2: a driver that refuses the change leaves the record and the stored set alone");
    net_setup_one("home", "workingpw1", false);
    net_router("home", "workingpw1", -55);
    net_boot(); net_advance(10);
    TEST_CHECK(net_connected_on("home"), "connected");
    uint16_t no = s_wifi.att.no;
    g_net.wedged = true;
    net_submit("home", "typo-typo");
    net_advance(200);
    wifi_config_t *c = stub_wifi_last_sta_cfg();
    TEST_CHECK(strcmp((const char *)c->sta.password, s_wifi.att.password) == 0, "the record names the password the driver holds");
    TEST_CHECK(strcmp(s_wifi.att.password, "workingpw1") == 0 && s_wifi.att.no == no, "refused change: the record is unchanged");
    TEST_CHECK(!net_nvs_has("home", "typo-typo"), "nothing stored");
    TEST_CHECK(s_wifi.join_note != WIFI_PROV_JOIN_NOTE_TRYING_NEW, "the page does not claim the new password is being tried");
    net_end();
}

// M2: the failure history is written when a link is proven and changed, never per tick during an outage.
static void r2_history_writes_only_on_change(void)
{
    TEST_SECTION("R2 M2: history written only on a change; a dead strong entry does not come first again after a reboot");
    net_setup_one("strong", "typo-typo", false);
    int hs = net_router("strong", "strongrealpw", -40);
    int hh = net_router("home", "workingpw1", -70);
    s_wifi.saved_nets.count = 2;
    snprintf(s_wifi.saved_nets.nets[1].ssid, 33, "home");
    snprintf(s_wifi.saved_nets.nets[1].password, 65, "workingpw1");
    nvs_save_saved_nets();
    net_boot();
    net_advance(300);
    TEST_CHECK(net_connected_on("home"), "the board finds the good weaker network by itself");
    // outage of both routers for 2 hours, then back: count history changes
    wifi_net_history_t seen = s_wifi.hist_saved;
    int writes = 0;
    net_router_set_up(hh, false);
    for (int s = 0; s < 7200; s++) {
        net_advance(1);
        if (memcmp(&seen, &s_wifi.hist_saved, sizeof(seen)) != 0) { writes++; seen = s_wifi.hist_saved; }
    }
    net_router_set_up(hh, true);
    for (int s = 0; s < 300; s++) {
        net_advance(1);
        if (memcmp(&seen, &s_wifi.hist_saved, sizeof(seen)) != 0) { writes++; seen = s_wifi.hist_saved; }
    }
    printf("R2 M2: history blob written %d times over a 2 h outage and the return\n", writes);
    TEST_CHECK(writes <= 2, "no flash write per tick during an outage");
    TEST_CHECK(net_connected_on("home"), "back on the network that worked");
    net_boot();
    int first_try_on_home = -1;
    for (int s = 0; s < 12 && first_try_on_home < 0; s++) {
        net_advance(1);
        if (net_connected_on("home")) first_try_on_home = s + 1;
    }
    TEST_CHECK(first_try_on_home > 0, "after a reboot the last working network is tried first (connected within 12 s)");
    (void)hs;
    net_end();
}

// ---------------- AUDIT5FIX-R2: randomized order and timing of everything the operator, the router and the radio do ----------------
// Per run (seed from a fixed list): one or two saved networks (right or typo'd passwords, one maybe strong and dead),
// static or dynamic IP, hidden or silent routers; then 4 to 10 random events with random gaps (0 to 90 s, mostly
// short, so the races fall on the 60 s window, the 30 s ticks and the handshake): submit (right, typo, new name),
// router restart (maybe with a new password), late DHCP lease, one lost handshake, reboot, AP mode and back.
// Checked every simulated second:
//   I1 the credentials the driver holds (last config it accepted) are the ones the attempt record names;
//   I2 a password that works is never replaced in the stored set by one that does not;
//   I3 the page text agrees with the record (old password shown only when the driver uses a stored entry, ...);
//   I4 "connected" means the driver is linked to a router with the record's credentials and holds a lease;
//   I5 the last working network is one a link was really proven on.
// And at the end, with the routers reachable and at least one valid stored or pending password: connected within
// RND_SETTLE_S, by itself.
#define RND_SETTLE_S 3600
#define RND_RUNS 4000
typedef struct {
    uint32_t st;
    int fails;
    int runs, valid_runs, connected_runs;
    int worst_settle;
    int ev_count[12];
    char first_fail[600];
    int up_at[NET_MAX_ROUTERS];            // second at which a restarting router is back (0 = not restarting)
    bool stored_ok_before[NET_MAX_ROUTERS];
    bool ever_linked[NET_MAX_ROUTERS];
    int transients_left;
    uint32_t seed;
    char script[400];
    char worst_script[400];
    int slow_runs;
    uint32_t worst_seed;
} rnd_t;
static rnd_t g_rnd;
static uint32_t rnd_u32(void)
{
    uint32_t x = g_rnd.st;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g_rnd.st = x ? x : 1u;
    return g_rnd.st;
}
static int rnd_range(int lo, int hi) { return lo + (int)(rnd_u32() % (uint32_t)(hi - lo + 1)); }
static bool rnd_pct(int p) { return (int)(rnd_u32() % 100u) < p; }
static void rnd_fail(const char *what)
{
    g_rnd.fails++;
    if (g_rnd.first_fail[0] == '\0') {
        snprintf(g_rnd.first_fail, sizeof(g_rnd.first_fail), "seed %u t=%d: %s | %s", (unsigned)g_rnd.seed, g_net.now, what, g_rnd.script);
    }
}
static int rnd_router_of(const char *ssid)
{
    for (int i = 0; i < g_net.nr; i++) if (strcmp(g_net.r[i].ssid, ssid) == 0) return i;
    return -1;
}
static void rnd_check_now(bool first_call_of_step)
{
    (void)first_call_of_step;
    // I1: what the driver holds is what the record names
    if (s_wifi.att.no != 0) {
        wifi_config_t *c = stub_wifi_last_sta_cfg();
        if (strcmp((const char *)c->sta.ssid, s_wifi.att.ssid) != 0 || strcmp((const char *)c->sta.password, s_wifi.att.password) != 0) {
            rnd_fail("I1 the driver holds other credentials than the attempt record names");
        }
    }
    // I2: a working stored password is never replaced by a non-working one
    for (int i = 0; i < g_net.nr; i++) {
        const char *pw = net_stored_pw(g_net.r[i].ssid);
        bool ok = pw && strcmp(pw, g_net.r[i].pw) == 0;
        if (g_rnd.stored_ok_before[i] && !ok && pw != NULL) {
            rnd_fail("I2 a working stored password was replaced by one that does not work");
        }
        g_rnd.stored_ok_before[i] = ok;
    }
    // I3: the page text agrees with the record
    uint8_t n = s_wifi.join_note;
    if (n == WIFI_PROV_JOIN_NOTE_TRYING_NEW && !(s_wifi.pending_valid && s_wifi.att.src == WIFI_ATT_PENDING &&
                                              strcmp(s_wifi.att.password, s_wifi.pending_password) == 0 &&
                                              strcmp(s_wifi.att.ssid, s_wifi.pending_ssid) == 0))
        rnd_fail("I3 'trying the new password' while the driver does not use it");
    if (n == WIFI_PROV_JOIN_NOTE_USING_OLD && !(s_wifi.pending_valid && s_wifi.att.src == WIFI_ATT_STORED))
        rnd_fail("I3 'using the old password' while the driver does not use a stored entry");
    if ((n == WIFI_PROV_JOIN_NOTE_REJECTED || n == WIFI_PROV_JOIN_NOTE_GAVE_UP) &&
        !(!s_wifi.pending_valid && s_wifi.att.src == WIFI_ATT_STORED))
        rnd_fail("I3 'refused/gave up, the old one is in use' while the driver does not use a stored entry");
    if (n == WIFI_PROV_JOIN_NOTE_KEPT_OLD && !(s_wifi.state == WIFI_PROV_STATE_CONNECTED && s_wifi.att.src == WIFI_ATT_STORED))
        rnd_fail("I3 'connected with the old password' while not connected on a stored entry");
    if (s_wifi.pending_valid && s_wifi.pending_first && n != WIFI_PROV_JOIN_NOTE_NONE)
        rnd_fail("I3 a note about an old password on the first network");
    // I4 / I5
    if (s_wifi.state == WIFI_PROV_STATE_CONNECTED && s_wifi.mode == WIFI_PROV_MODE_HOME) {
        bool ok = g_net.linked >= 0 && strcmp(g_net.r[g_net.linked].ssid, s_wifi.att.ssid) == 0 &&
                  strcmp(g_net.r[g_net.linked].pw, s_wifi.att.password) == 0;
        if (!ok) rnd_fail("I4 CONNECTED but the driver is not linked with the record's credentials");
        else if (s_wifi.ip_mode != WIFI_PROV_IP_MODE_STATIC && g_stub_netif_ip_addr == 0)
            rnd_fail("I4 CONNECTED without a lease");
        else g_rnd.ever_linked[g_net.linked] = true;
    }
    if (s_wifi.hist.last_good[0] != '\0') {
        int r = rnd_router_of(s_wifi.hist.last_good);
        if (r < 0 || !g_rnd.ever_linked[r]) rnd_fail("I5 the last working network was never really linked");
    }
}
static void rnd_advance(int seconds)
{
    for (int s = 0; s < seconds; s++) {
        for (int i = 0; i < g_net.nr; i++) {
            if (g_rnd.up_at[i] && g_net.now >= g_rnd.up_at[i]) { g_rnd.up_at[i] = 0; net_router_set_up(i, true); }
        }
        net_advance(1);
        rnd_check_now(false);
    }
}
static bool rnd_valid_known(void)
{
    // some reachable router has a password the board knows (stored, or pending for it)
    for (int i = 0; i < g_net.nr; i++) {
        if (!g_net.r[i].up) continue;
        const char *pw = net_stored_pw(g_net.r[i].ssid);
        if (pw && strcmp(pw, g_net.r[i].pw) == 0) return true;
        if (s_wifi.pending_valid && strcmp(s_wifi.pending_ssid, g_net.r[i].ssid) == 0 &&
            strcmp(s_wifi.pending_password, g_net.r[i].pw) == 0) return true;
    }
    return false;
}
static void r3_cmd(wifi_cmd_type_t t);
static void r3_cmd_static(void);
static void rnd_run(uint32_t seed)
{
    memset(&g_rnd.up_at, 0, sizeof(g_rnd.up_at));
    memset(&g_rnd.stored_ok_before, 0, sizeof(g_rnd.stored_ok_before));
    memset(&g_rnd.ever_linked, 0, sizeof(g_rnd.ever_linked));
    g_rnd.st = seed ? seed : 1u;
    g_rnd.seed = seed;
    g_rnd.transients_left = 2;
    g_rnd.script[0] = '\0';
    bool use_static = rnd_pct(40);
    bool two = rnd_pct(55);
    net_setup_one("home", rnd_pct(65) ? "homepw-0001" : "typo-home-1", use_static);
    int h = net_router("home", "homepw-0001", (int8_t)rnd_range(-80, -45));
    int o = -1;
    if (two) {
        o = net_router("other", "otherpw-0002", (int8_t)rnd_range(-80, -45));
        s_wifi.saved_nets.count = 2;
        snprintf(s_wifi.saved_nets.nets[1].ssid, sizeof(s_wifi.saved_nets.nets[1].ssid), "other");
        snprintf(s_wifi.saved_nets.nets[1].password, sizeof(s_wifi.saved_nets.nets[1].password), "%s",
                 rnd_pct(50) ? "otherpw-0002" : "typo-other-2");
        if (rnd_pct(50)) { // the typo'd entry first (the strong dead network of a first set-up)
            saved_net_t t = s_wifi.saved_nets.nets[0]; s_wifi.saved_nets.nets[0] = s_wifi.saved_nets.nets[1]; s_wifi.saved_nets.nets[1] = t;
        }
        nvs_save_saved_nets();
    }
    if (use_static) nvs_save_ip_config();
    g_net.r[h].hidden = rnd_pct(15);
    g_net.r[h].silent = rnd_pct(10);
    g_net.r[h].bad_reason = (int[]){ 0, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, WIFI_REASON_HANDSHAKE_TIMEOUT }[rnd_range(0, 2)];
    if (o >= 0) g_net.r[o].bad_reason = g_net.r[h].bad_reason;
    for (int i = 0; i < g_net.nr; i++) g_rnd.stored_ok_before[i] = false;
    net_boot();
    int events = rnd_range(4, 10);
    bool ap_mode = false;
    for (int e = 0; e < events; e++) {
        rnd_advance(rnd_pct(40) ? rnd_range(0, 4) : rnd_range(5, 90));
        int kind = rnd_range(0, 11);
        g_rnd.ev_count[kind]++;
        { size_t n = strlen(g_rnd.script); if (n + 24 < sizeof(g_rnd.script)) snprintf(g_rnd.script + n, 24, "[t%d k%d]", g_net.now, kind); }
        int r = (o >= 0 && rnd_pct(40)) ? o : h;
        switch (kind) {
        case 0: // submit the right password
            net_submit(g_net.r[r].ssid, g_net.r[r].pw);
            break;
        case 1: // submit a typo
            net_submit(g_net.r[r].ssid, "typo-typo-9");
            break;
        case 2: // router restart, maybe with a new password
            net_router_set_up(r, false);
            g_rnd.up_at[r] = g_net.now + rnd_range(3, 120);
            if (rnd_pct(40)) {
                snprintf(g_net.r[r].pw, sizeof(g_net.r[r].pw), "new-%s-%d", g_net.r[r].ssid, rnd_range(10, 99));
                g_rnd.stored_ok_before[r] = false; // the stored password stopped working by itself, not by our doing
            }
            break;
        case 3: // the lease comes late from now on
            g_net.dhcp_s = rnd_pct(30) ? 0 : rnd_range(3, 55);
            break;
        case 4: // one lost handshake
            if (g_rnd.transients_left > 0) { g_rnd.transients_left--; g_net.transient++; }
            break;
        case 5: // reboot
            net_boot();
            break;
        case 6: // AP mode for a while
            if (!ap_mode) { net_set_mode(WIFI_PROV_MODE_AP); ap_mode = true; }
            break;
        case 7: // back to home mode
            if (ap_mode) { net_set_mode(WIFI_PROV_MODE_HOME); ap_mode = false; }
            break;
        case 9: // static IP to DHCP and back: DHCP now (a late lease maybe), static again at the next event of this kind
            if (s_wifi.ip_mode == WIFI_PROV_IP_MODE_STATIC) { r3_cmd(CMD_SET_DHCP); }
            else { g_net.dhcp_s = 0; r3_cmd_static(); }
            break;
        case 10: // the operator sets the static address (again), or goes back to DHCP: the other way round
            if (s_wifi.ip_mode == WIFI_PROV_IP_MODE_STATIC) { r3_cmd_static(); }
            else { r3_cmd(CMD_SET_DHCP); }
            break;
        case 11: { // forget a network
            wifi_cmd_t fc; memset(&fc, 0, sizeof(fc)); fc.type = CMD_FORGET_NETWORK; fc.slot_idx = -1;
            snprintf(fc.args.forget_network.ssid, sizeof(fc.args.forget_network.ssid), "%s", g_net.r[r].ssid);
            xQueueSend(s_wifi_cmd_queue, &fc, 0);
            net_pump();
            g_rnd.stored_ok_before[r] = false; // gone by the operator's own hand
            break;
        }
        default: // a new second network, maybe with a typo
            if (o < 0 && g_net.nr < NET_MAX_ROUTERS) {
                o = net_router("other", "otherpw-0002", (int8_t)rnd_range(-80, -45));
                g_net.r[o].bad_reason = g_net.r[h].bad_reason;
                net_submit("other", rnd_pct(50) ? "otherpw-0002" : "typo-other-2");
            }
            break;
        }
        net_pump();
        rnd_check_now(true);
    }
    // the operator leaves AP mode, the routers come back, nothing else happens: the board must find its way alone
    if (ap_mode) { net_set_mode(WIFI_PROV_MODE_HOME); ap_mode = false; }
    for (int i = 0; i < g_net.nr; i++) {
        if (!g_net.r[i].up) { g_rnd.up_at[i] = 0; net_router_set_up(i, true); }
        g_rnd.up_at[i] = 0;
    }
    g_net.transient = 0;
    rnd_advance(8); // let the pending try or two settle before judging what is "known"
    bool valid = rnd_valid_known();
    g_rnd.runs++;
    if (valid) {
        g_rnd.valid_runs++;
        int t0 = g_net.now, done = -1;
        for (int s = 0; s < RND_SETTLE_S; s++) {
            rnd_advance(1);
            if (net_connected_on("home") || (o >= 0 && net_connected_on("other"))) { if (done < 0) done = g_net.now - t0; break; }
        }
        if (done < 0) {
            rnd_fail("end: routers reachable, a valid password known, still not connected after the settle time");
            if (g_rnd.fails == 1) {
                printf("  DUMP seed %u static=%d state=%d mode=%d att{no=%u src=%u ssid=%s pw=%s live=%d vis=%d} pending=%d{%s/%s first=%d turn=%d rej=%u tries=%u} hist{mask=%02x last=%s} note=%d fb_active=%d\n",
                       (unsigned)seed, (int)(s_wifi.ip_mode == WIFI_PROV_IP_MODE_STATIC), (int)s_wifi.state, (int)s_wifi.mode,
                       (unsigned)s_wifi.att.no, (unsigned)s_wifi.att.src, s_wifi.att.ssid, s_wifi.att.password, (int)s_wifi.att.live,
                       (int)s_wifi.att.visible, (int)s_wifi.pending_valid, s_wifi.pending_ssid, s_wifi.pending_password,
                       (int)s_wifi.pending_first, (int)s_wifi.pending_turn_new, (unsigned)s_wifi.pending_rejects,
                       (unsigned)s_wifi.pending_tries, (unsigned)s_wifi.hist.failed_mask, s_wifi.hist.last_good,
                       (int)s_wifi.join_note, (int)s_wifi.ap_fallback_active);
                for (int i = 0; i < s_wifi.saved_nets.count; i++) printf("  DUMP saved[%d] %s / %s\n", i, s_wifi.saved_nets.nets[i].ssid, s_wifi.saved_nets.nets[i].password);
                for (int i = 0; i < g_net.nr; i++) printf("  DUMP router[%d] %s / %s up=%d hidden=%d silent=%d rssi=%d\n", i, g_net.r[i].ssid, g_net.r[i].pw, (int)g_net.r[i].up, (int)g_net.r[i].hidden, (int)g_net.r[i].silent, (int)g_net.r[i].rssi);
                printf("  DUMP script: %s\n", g_rnd.script);
            }
        }
        else {
            g_rnd.connected_runs++;
            if (done > 300) g_rnd.slow_runs++;
            if (done > g_rnd.worst_settle) { g_rnd.worst_settle = done; g_rnd.worst_seed = seed; snprintf(g_rnd.worst_script, sizeof(g_rnd.worst_script), "%s", g_rnd.script); }
        }
    }
    net_end();
}
static void net_randomized_runs(void)
{
    TEST_SECTION("AUDIT5FIX-R2 randomized: order and timing of submit, router restart, late lease, lost handshake, reboot, AP mode");
    memset(&g_rnd, 0, sizeof(g_rnd));
    for (int i = 1; i <= RND_RUNS; i++) {
        rnd_run(0x9E3779B1u * (uint32_t)i + 0x2545F491u);
        if (g_rnd.fails > 20) break;
    }
    printf("RND: %d runs, %d with a valid password known, %d connected by themselves, worst settle %d s, "
           "event mix %d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d, failures %d\n", g_rnd.runs, g_rnd.valid_runs, g_rnd.connected_runs,
           g_rnd.worst_settle, g_rnd.ev_count[0], g_rnd.ev_count[1], g_rnd.ev_count[2], g_rnd.ev_count[3], g_rnd.ev_count[4],
           g_rnd.ev_count[5], g_rnd.ev_count[6], g_rnd.ev_count[7], g_rnd.ev_count[8], g_rnd.ev_count[9], g_rnd.ev_count[10], g_rnd.ev_count[11], g_rnd.fails);
    printf("RND: %d runs needed more than 300 s to settle; worst seed %u script %s\n", g_rnd.slow_runs, (unsigned)g_rnd.worst_seed, g_rnd.worst_script);
    if (g_rnd.first_fail[0]) printf("RND first failure: %s\n", g_rnd.first_fail);
    TEST_CHECK(g_rnd.fails == 0, "RND no invariant broken in any run");
    TEST_CHECK(g_rnd.runs >= 3000, "RND at least 3000 runs");
    TEST_CHECK(g_rnd.valid_runs * 2 > g_rnd.runs, "RND most runs end with a valid password known (the test is not vacuous)");
}


// ---------------- AUDIT5FIX-R3: the four review MEDIUM findings and the wait, through the real path ----------------
static void r3_cmd(wifi_cmd_type_t t)
{
    wifi_cmd_t c; memset(&c, 0, sizeof(c)); c.type = t; c.slot_idx = -1;
    xQueueSend(s_wifi_cmd_queue, &c, 0); net_pump();
}
static void r3_cmd_static(void)
{
    wifi_cmd_t c; memset(&c, 0, sizeof(c)); c.type = CMD_SET_STATIC_IP; c.slot_idx = -1;
    strcpy(c.args.set_static_ip.ip, "192.168.1.50"); strcpy(c.args.set_static_ip.netmask, "255.255.255.0");
    strcpy(c.args.set_static_ip.gateway, "192.168.1.1");
    xQueueSend(s_wifi_cmd_queue, &c, 0); net_pump();
}

static void r3_m1_unanswered_first_frame(void)
{
    TEST_SECTION("R3 M1: three unanswered first frames (reason 2) never discard a right new password");
    net_setup_one("home", "workingpw1", false);
    int h = net_router("home", "workingpw1", -80);
    net_boot(); net_advance(10);
    snprintf(g_net.r[h].pw, sizeof(g_net.r[h].pw), "newrouterpw"); // the router's password changed (it restarts)
    net_router_set_up(h, false); net_advance(5);
    net_submit("home", "newrouterpw");
    net_advance(20);
    g_net.transient_reason = 2; g_net.transient = 3; // beacons are back, the first auth requests stay unanswered
    net_router_set_up(h, true);
    net_advance(3600);
    TEST_CHECK(net_connected_on("home") && strcmp(net_stored_pw("home"), "newrouterpw") == 0 && net_nvs_has("home", "newrouterpw"),
               "the right new password is proven and kept after three unanswered tries");
    TEST_CHECK(s_wifi.join_note != WIFI_PROV_JOIN_NOTE_REJECTED, "the page does not claim a refusal");
    net_end();
}

static void r3_m2_history_count_mismatch(void)
{
    TEST_SECTION("R3 M2: a history that counts more entries than are stored (downgrade in between) still remembers failures");
    for (int variant = 0; variant < 2; variant++) {
        net_setup_one("dead", "typo-typo1", false);
        net_router("dead", "realdeadpw", -40);
        net_router("home", "workingpw1", -70);
        s_wifi.saved_nets.count = 2;
        snprintf(s_wifi.saved_nets.nets[1].ssid, 33, "home"); snprintf(s_wifi.saved_nets.nets[1].password, 65, "workingpw1");
        nvs_save_saved_nets();
        memset(&s_wifi.hist, 0, sizeof(s_wifi.hist));
        snprintf(s_wifi.hist.last_good, 33, "%s", variant ? "" : "gone");
        uint8_t keep = s_wifi.saved_nets.count; s_wifi.saved_nets.count = 3; // the blob was written with three entries
        memset(&s_wifi.hist_saved, 0xAA, sizeof(s_wifi.hist_saved));
        nvs_save_history();
        s_wifi.saved_nets.count = keep;
        for (int b = 0; b < 2; b++) {
            net_boot();
            int at = -1;
            for (int s = 1; s <= 600 && at < 0; s++) { net_advance(1); if (net_connected_on("home")) at = s; }
            TEST_CHECK(at > 0 && at < 300, "the dead strong entry is passed over and the good weaker one joins (before and after a reboot)");
        }
        net_end();
    }
}

static void r3_m3_ip_change(void)
{
    TEST_SECTION("R3 M3: changing static IP / DHCP on a live link leaves CONNECTED at once and arms the fallback");
    // static -> DHCP, the lease comes after 20 s
    net_setup_one("home", "workingpw1", true);
    net_router("home", "workingpw1", -55);
    nvs_save_ip_config();
    net_boot(); s_wifi.static_ip_confirmed = true; net_advance(10);
    s_wifi.ap_fallback_active = false; g_stub_wifi_mode = WIFI_MODE_STA;
    TEST_CHECK(net_connected_on("home") && s_wifi.att.static_ip, "static: connected, the record says static");
    g_net.dhcp_s = 20;
    uint16_t no0 = s_wifi.att.no;
    r3_cmd(CMD_SET_DHCP);
    TEST_CHECK(s_wifi.att.no != no0 && !s_wifi.att.static_ip, "the new IP setup is in the record (a new attempt)");
    TEST_CHECK(s_wifi.state != WIFI_PROV_STATE_CONNECTED, "right after the change the state is not CONNECTED");
    int lease_at = -1, bad = 0;
    for (int s = 1; s <= 60 && lease_at < 0; s++) {
        net_advance(1);
        if (s_wifi.state == WIFI_PROV_STATE_CONNECTED && g_stub_netif_ip_addr == 0) bad++;
        if (net_connected_on("home") && g_stub_netif_ip_addr != 0) lease_at = s;
    }
    TEST_CHECK(bad == 0, "never CONNECTED without a lease after the change");
    TEST_CHECK(lease_at > 0 && lease_at <= 30, "connected with the lease after about 20 s");
    // ... and back to static
    uint16_t no1 = s_wifi.att.no;
    g_net.dhcp_s = 0; // a static address needs no lease
    r3_cmd_static();
    TEST_CHECK(s_wifi.att.no != no1 && s_wifi.att.static_ip, "DHCP -> static: the record says static again");
    net_advance(15);
    TEST_CHECK(g_net.linked >= 0 && s_wifi.att.static_ip && g_stub_netif_ip_addr != 0 && s_wifi.state != WIFI_PROV_STATE_RECONNECTING,
               "linked on the static setup (the page waits for the operator to confirm a static address)");
    net_end();
    // static -> DHCP where no DHCP server answers: the fallback AP comes at the normal 60 s
    net_setup_one("home", "workingpw1", true);
    net_router("home", "workingpw1", -55);
    nvs_save_ip_config();
    net_boot(); s_wifi.static_ip_confirmed = true; net_advance(10);
    s_wifi.ap_fallback_active = false; g_stub_wifi_mode = WIFI_MODE_STA;
    g_net.dhcp_s = 100000;
    r3_cmd(CMD_SET_DHCP);
    int left_at = -1, ap_at = -1;
    for (int s = 1; s <= 200; s++) {
        net_advance(1);
        if (s_wifi.state != WIFI_PROV_STATE_CONNECTED && left_at < 0) left_at = s;
        if (g_stub_wifi_mode == WIFI_MODE_APSTA && ap_at < 0) ap_at = s;
    }
    TEST_CHECK(left_at >= 0 && left_at <= 3, "no DHCP server: CONNECTED ends within 3 s");
    TEST_CHECK(ap_at > 0 && ap_at <= 70, "no DHCP server: the fallback AP is up by about 60 s, not 180 s");
    net_end();
}

static void r3_m4_first_network_note(void)
{
    TEST_SECTION("R3 M4: the 'router refused' note ends once the board is connected with that password");
    net_setup_one("x", "xxxxxxxx", false);
    memset(&s_wifi.saved_nets, 0, sizeof(s_wifi.saved_nets)); nvs_save_saved_nets();
    net_boot();
    net_router("home", "rightpw-1", -80);
    g_net.transient = 3;
    s_wifi.state = WIFI_PROV_STATE_UNPROVISIONED;
    net_submit("home", "rightpw-1");
    net_advance(60);
    net_advance(3600);
    TEST_CHECK(net_connected_on("home"), "joined with the right password after three lost handshakes");
    TEST_CHECK(s_wifi.join_note != WIFI_PROV_JOIN_NOTE_REJECTED_FIRST, "the page no longer says the router refused the password");
    net_end();
}

static void r3_late_disconnect_event(void)
{
    TEST_SECTION("R3 L6/L2: the driver's disconnect event comes late; the owner waits for it before it changes anything");
    int delays[3] = { 1, 10, 35 }; // waits of 50 ms: right away, half a second, 1.75 s (the bound is 2 s)
    for (int d = 0; d < 3; d++) {
        net_setup_one("home", "workingpw1", false);
        net_router("home", "workingpw1", -55);
        net_boot(); net_advance(10);
        TEST_CHECK(net_connected_on("home"), "connected");
        uint16_t no0 = s_wifi.att.no;
        g_net.disc_delay_steps = delays[d];
        int delivered0 = g_net.disc_delivered;
        net_submit("home", "typo-typo");
        TEST_CHECK(g_net.disc_delivered == delivered0 + 1 && !g_net.disc_pending, "the event arrived while the owner waited, before it changed anything");
        TEST_CHECK(g_net.disc_tag_no == no0, "the event carries the number of the try it ends, not of the new one");
        g_net.disc_delay_steps = 0;
        net_advance(5);
        TEST_CHECK(strcmp(net_stored_pw("home"), "workingpw1") == 0, "the working password is untouched");
        net_end();
    }
}

static void run_net_model_tests(void)
{
    rv_static_typo_mid_handshake(); rv_submit_while_connecting(); rv_slow_dhcp(); rv_one_transient(); rv_first_setup_typo();
    net_wrong_password_while_connected(false);
    net_wrong_password_while_connected(true);
    net_power_loss_at_every_step();
    net_right_new_password(false);
    net_right_new_password(true);
    net_router_away_longer_than_the_timeout();
    net_new_stronger_network_with_typo();
    net_hidden_second_network();
    net_ap_mode_clears_pending();
    net_open_network();
    net_return_to_last_working_even_if_weaker();
    net_commit_needs_association();
    net_silent_wrong_password_is_bounded();
    net_missed_ip_event();
    r2_typo_refusal_time();
    r2_old_attempt_events();
    r2_history_writes_only_on_change();
    r2_driver_refuses_change();
    r3_m1_unanswered_first_frame();
    r3_m2_history_count_mismatch();
    r3_m3_ip_change();
    r3_m4_first_network_note();
    r3_late_disconnect_event();
    net_randomized_runs();
}


void run_test_wifi_prov(void)
{
    run_net_model_tests();
    test_refused_record_never_readopts_legacy();
    test_transient_read_error_is_retried_and_hint();
    test_static_ip_problem_text();
    test_static_ip_confirmed_false_at_boot();
    test_wifi_prov_start_sets_ram_storage();
    test_static_wrong_address_keeps_ap_up();
    test_static_correct_address_would_confirm();
    test_confirm_static_reachable_drops_ap();
    test_confirm_static_reachable_state_changed_since();
    test_dhcp_got_ip_drops_ap_immediately();
    test_static_already_confirmed_got_ip_drops_ap();
    test_set_static_ip_resets_confirmation();
    test_set_static_ip_rejects_ap_subnet();
    test_set_static_ip_dns_validation();
    test_set_static_ip_stores_and_clears_dns();
    test_dns_nvs_round_trip();
    test_legacy_default_wifi_erase_keeps_board_unprovisioned();
    test_empty_legacy_namespace_is_not_found();
    test_main_load_keeps_ap_mode_saved_as_u8_only();
    test_legacy_wifi_migration_is_one_shot();
    test_interrupted_first_migration_retries_next_boot();
    test_legacy_migration_failures_never_lose_credential();
    test_forget_last_network_survives_reboot();
    test_embedded_nul_refused();
    test_mode_and_ap_name_change_survives_reboot();
    test_apply_sta_config_dns();
    test_dns_query_admission();
    test_saved_nets_loader_hardening();
    test_ap_setters_reject_nul();
    test_static_ip_strict_validation();
    test_sta_wpa2_min_pmf_capable();
    test_status_ap_password_gate();
    test_set_dhcp_resets_confirmation();
    test_reply_slot_normal_roundtrip();
    test_reply_slot_abandon_then_owner_recycles();
    test_reply_slot_timeout_races_a_completed_reply_never_leaks();
    test_reply_slot_stale_generation_never_matches_after_reuse();
    test_do_add_network_sets_connecting_and_defers_the_join();
    test_do_set_mode_home_sets_connecting_and_defers_the_join();
    test_is_unprovisioned_requires_no_saved_network();
    test_ap_fallback_tick_raises_ap_after_timeout();
    test_got_ip_defers_ap_teardown_while_ap_session_active();
    test_got_ip_drops_ap_for_lan_only_session_even_with_auth_on();
    test_got_ip_defers_ap_teardown_auth_on_with_ap_client_but_no_session();
    test_got_ip_drops_ap_when_no_session_active();
    test_got_ip_defers_ap_teardown_auth_off_with_ap_client();
    test_got_ip_drops_ap_auth_off_no_ap_client();
    test_confirm_static_reachable_defers_ap_teardown_while_session_active();
    test_rescan_tick_retries_deferred_teardown_until_session_ends();
    test_ap_fallback_tick_leaves_running_ap_alone();
    test_disconnect_while_fallback_ap_up_waits_for_rescan();
    test_rescan_tick_recovers_from_missed_disconnect_while_connected();
    test_ap_fallback_tick_rearms_on_set_mode_failure();
    test_forgotten_last_network_opens_setup_ap();
    test_lost_ip_event_posts_disconnect_handling();
    test_rescan_timer_ensure();
    test_rescan_missed_disconnect_with_deferred_teardown();
    test_reconcile_sta_state_drops_ap_when_link_regained();
    test_reconcile_sta_state_defers_ap_drop_while_session_active();
    test_reconcile_sta_state_no_ap_action_when_state_already_agreed();
    test_reconcile_sta_state_never_touches_operator_chosen_ap();
    test_got_ip_after_reconcile_dropped_ap_is_a_no_op();
    test_teardown_and_mode_changes_clear_fallback_active();
    test_arrived_on_ap_plain_af_inet_not_matching();
    test_arrived_on_ap_plain_af_inet_matches();
    test_arrived_on_ap_v4_mapped_af_inet6_matches();
    test_arrived_on_ap_v4_mapped_af_inet6_uppercase_matches();
    test_arrived_on_ap_v4_mapped_af_inet6_lan_address_no_match();
    test_arrived_on_ap_getsockname_failure_fails_closed();
    test_static_reachability_af_inet_matches();
    test_static_reachability_v4_mapped_af_inet6_matches();
    test_static_reachability_v4_mapped_af_inet6_no_match();
    test_static_reachability_refuses_legacy_ap_subnet_static_ip();
    test_r2d_add_network_upsert_full_and_persist();
    test_new_password_never_replaces_the_working_one_before_a_join();
    test_wpa_password_rule();
    test_r2d_forget_network_compacts_and_persists();
    test_r2d_saved_networks_getters();
    test_r2d_simple_getters();
    test_r2d_sta_ip_cache();
    test_r2d_do_scan();
}

int main(void)
{
    run_test_wifi_prov();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
