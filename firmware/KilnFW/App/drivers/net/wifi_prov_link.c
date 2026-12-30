/* wifi_prov.c split (2026-09-04, ROADMAP.md M15 A3) -- Wi-Fi driver config
 * application, the Wi-Fi/IP event handlers, the AP-fallback and periodic
 * rescan timers, ground-truth reconciliation, and the captive-portal DNS
 * hijack task. See wifi_prov_internal.h's top-of-file comment for the full
 * split rationale and file map. Move-only: no logic, ordering, naming or
 * visibility change beyond widening former `static` symbols this split's
 * sibling files now call directly.
 *
 * As documented at length in wifi_prov.c (unchanged by this split): every
 * function here that is reachable from an esp_event handler or an esp_timer
 * callback runs on owner_task(), never on the Wi-Fi driver's own
 * default-event-loop task or the timer service task -- those two only ever
 * post_event() and return. s_wifi has exactly one writer no matter which of
 * these four files a given piece of that writer's logic now lives in. */

#include "wifi_prov_internal.h"

#include <ctype.h>
#include <string.h>
#include "esp_attr.h" /* EXT_RAM_BSS_ATTR */

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "stack_margin.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "lwip/dns.h"
#include "lwip/inet.h"
#include "lwip/ip4_addr.h"
#include "lwip/sockets.h"

#include "settings.h"
#include "time_sync.h"

/* 2026-09-28 owner request: "reconnect to wifi ... when there are no users
 * logged in to the website". Both http_session_iface.h and
 * http_auth_policy_iface.h are flat INCLUDE_DIRS entries of the SAME
 * `drivers` component as everything under net/, so this cross-subdirectory
 * include needs no path tricks -- confirmed against
 * firmware/KilnFW/App/drivers/CMakeLists.txt before adding it. */
#include "http_auth_policy_iface.h"
#include "http_session_iface.h"
#include "startup_faults.h"

/* ---- Wi-Fi driver config helpers -------------------------------------- */

void apply_ap_config(void)
{
    wifi_config_t ap_cfg = { 0 };
    const char *ssid = s_wifi.has_ap_ssid_override ? s_wifi.ap_ssid : WIFI_AP_SSID;
    strncpy((char *)ap_cfg.ap.ssid, ssid, sizeof(ap_cfg.ap.ssid) - 1);
    ap_cfg.ap.ssid_len = strlen((char *)ap_cfg.ap.ssid);
    ap_cfg.ap.channel = WIFI_AP_CHANNEL;
    ap_cfg.ap.max_connection = 4;
    const char *pw = s_wifi.has_ap_password_override ? s_wifi.ap_password : WIFI_AP_DEFAULT_PASSWORD;
    if (strlen(pw) >= 8) {
        strncpy((char *)ap_cfg.ap.password, pw, sizeof(ap_cfg.ap.password) - 1);
        ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        /* WPA2-PSK requires an 8-63 char password; a shorter configured
         * default would otherwise fail esp_wifi_set_config outright. Open is
         * safer than silently refusing to start the AP a phone needs to
         * reach in order to provision the board at all. */
        ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
        /* wifi_prov_set_ap_password() itself refuses a 1-7 char override, so
         * this only fires for a misconfigured KILNCTL_WIFI_AP_DEFAULT_PASSWORD
         * (Kconfig isn't validated the same way) or a deliberate empty
         * override (open AP). */
        ESP_LOGW(WIFI_PROV_TAG, "AP password is shorter than 8 chars -- AP is OPEN");
    }
    esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(WIFI_PROV_TAG, "esp_wifi_set_config(AP) failed: %s", esp_err_to_name(err));
    }
}

/* 2026-08-20, web-GUI-only: parses a dotted-quad IPv4 string via lwIP's
 * ip4addr_aton() (lwip/ip4_addr.h) into an esp_ip4_addr_t. Both types are a
 * single uint32_t addr in network byte order under the hood, hence the
 * plain .addr copy rather than a cast -- they are deliberately different
 * *types* (lwIP's own vs. esp_netif's public one) even though the layout
 * matches. Returns false (out left untouched) on anything that doesn't
 * parse, including empty/NULL -- callers must not feed that to
 * esp_netif_set_ip_info(). */
bool parse_ipv4(const char *s, esp_ip4_addr_t *out)
{
    if (!s || !*s) {
        return false;
    }
    ip4_addr_t addr;
    if (ip4addr_aton(s, &addr) == 0) {
        return false;
    }
    out->addr = addr.addr;
    return true;
}

/* Review fix (2026-09-29, round 3): single definition of "is this address in
 * the fallback AP's own 192.168.4.0/24 subnet", shared by
 * wifi_prov_set_static_ip() (refuses the write outright), the HTTP handler
 * (wifi_provision_http.c's ip_config_post_handler(), for a distinct 400
 * message instead of the generic "not a valid dotted-quad" one), and
 * wifi_prov_note_possible_static_reachability() (refuses to CONFIRM one,
 * covering a 192.168.4.x static IP already persisted in NVS from before this
 * restriction existed -- the setter guard alone cannot protect a config that
 * predates it). Returns false for a string that doesn't even parse as an
 * IPv4 address; callers that need to distinguish "malformed" from
 * "well-formed but in the AP subnet" call parse_ipv4() themselves first, same
 * as wifi_prov_set_static_ip() already did before this fix. esp_ip4_addr_t's
 * .addr is network byte order, so the first byte at this address is always
 * the IP's first octet regardless of host endianness. */
bool wifi_prov_ip_in_ap_subnet(const char *ip)
{
    esp_ip4_addr_t addr;
    if (!parse_ipv4(ip, &addr)) {
        return false;
    }
    const uint8_t *octets = (const uint8_t *)&addr.addr;
    return octets[0] == 192 && octets[1] == 168 && octets[2] == 4;
}

/* LOW-4: strict dotted-quad parse. lwIP's ip4addr_aton() also accepts
 * shorthand ("10.1", "167772161") and octal/hex octets, so the stored string
 * could differ from what the operator meant. This accepts only four decimal
 * octets 0-255 separated by single dots (no leading zeros, no signs, no
 * spaces, nothing trailing). */
bool wifi_prov_parse_strict_ipv4(const char *s, esp_ip4_addr_t *out)
{
    if (!s || !*s || strlen(s) >= WIFI_PROV_IPV4_STR_MAX) {
        return false;
    }
    uint8_t octets[4];
    const char *p = s;
    for (int i = 0; i < 4; i++) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        const char *start = p;
        unsigned v = 0;
        while (*p >= '0' && *p <= '9') {
            v = v * 10 + (unsigned)(*p - '0');
            if (v > 255) {
                return false;
            }
            p++;
        }
        if (p - start > 1 && *start == '0') {
            return false; /* leading zero: ambiguous octal */
        }
        octets[i] = (uint8_t)v;
        if (i < 3) {
            if (*p != '.') {
                return false;
            }
            p++;
        }
    }
    if (*p != '\0') {
        return false;
    }
    if (out) {
        memcpy(&out->addr, octets, 4); /* network byte order: first octet first in memory */
    }
    return true;
}

static uint32_t ipv4_host_order(const esp_ip4_addr_t *a)
{
    const uint8_t *o = (const uint8_t *)&a->addr;
    return ((uint32_t)o[0] << 24) | ((uint32_t)o[1] << 16) | ((uint32_t)o[2] << 8) | o[3];
}

/* A usable unicast host address inside the subnet `mask`: not 0.x, loopback,
 * multicast/class E/broadcast, and not the subnet's network or broadcast
 * address. */
static bool ipv4_usable_host(uint32_t a, uint32_t mask)
{
    uint8_t first = (uint8_t)(a >> 24);
    if (first == 0 || first == 127 || first >= 224) {
        return false;
    }
    if ((a & ~mask) == 0 || (a & ~mask) == ~mask) {
        return false;
    }
    return true;
}

/* LOW-4: whole static configuration makes sense: all three strictly dotted
 * quad, netmask a contiguous run of ones no longer than /30, ip and gateway
 * usable hosts of the same subnet, gateway distinct from ip. */
/* F4: returns NULL when valid, else a short operator-facing reason naming the
 * specific rule that failed. */
const char *wifi_prov_static_ip_config_problem(const char *ip, const char *netmask, const char *gateway)
{
    esp_ip4_addr_t a_ip, a_mask, a_gw;
    if (!wifi_prov_parse_strict_ipv4(ip, &a_ip) || !wifi_prov_parse_strict_ipv4(netmask, &a_mask) ||
        !wifi_prov_parse_strict_ipv4(gateway, &a_gw)) {
        return "ip/netmask/gateway must each be four plain decimal octets 0-255 (no leading zeros, e.g. 192.168.1.50)";
    }
    uint32_t ip_h = ipv4_host_order(&a_ip);
    uint32_t mask_h = ipv4_host_order(&a_mask);
    uint32_t gw_h = ipv4_host_order(&a_gw);
    uint32_t inv = ~mask_h;
    if (mask_h == 0 || (inv & (inv + 1u)) != 0) {
        return "netmask must be a contiguous run of ones (e.g. 255.255.255.0)";
    }
    if (inv < 3u) {
        return "netmask /31 and /32 are not supported; use /30 or shorter";
    }
    if (!ipv4_usable_host(ip_h, mask_h)) {
        return "ip is not a usable host address (network, broadcast, loopback, multicast or 0.x)";
    }
    if (!ipv4_usable_host(gw_h, mask_h)) {
        return "gateway is not a usable host address (network, broadcast, loopback, multicast or 0.x)";
    }
    if ((ip_h & mask_h) != (gw_h & mask_h)) {
        return "gateway is outside the ip/netmask subnet";
    }
    if (ip_h == gw_h) {
        return "gateway must differ from the ip";
    }
    return NULL;
}

bool wifi_prov_static_ip_config_valid(const char *ip, const char *netmask, const char *gateway)
{
    return wifi_prov_static_ip_config_problem(ip, netmask, gateway) == NULL;
}

static esp_err_t clear_backup_dns_cb(void *ctx)
{
    (void)ctx;
    ip_addr_t any;
    ip_addr_set_zero(&any);
    dns_setserver(ESP_NETIF_DNS_BACKUP, &any); /* lwIP slot 1 == ESP_NETIF_DNS_BACKUP */
    return ESP_OK;
}

/* Empties the lwIP BACKUP resolver. esp_netif_set_dns_info() cannot (it refuses
 * 0.0.0.0), and a DHCP lease only overwrites servers its offer includes, so after
 * static -> DHCP a statically configured dns2 would otherwise linger. */
void wifi_prov_clear_backup_dns(void)
{
    esp_err_t err = esp_netif_tcpip_exec(clear_backup_dns_cb, NULL);
    if (err != ESP_OK) {
        ESP_LOGW(WIFI_PROV_TAG, "clearing the backup DNS server failed: %s", esp_err_to_name(err));
    }
}

/* Configures the STA driver for whatever is currently in s_wifi.active_ssid/
 * active_password -- callers are responsible for having set those first (see
 * select_and_apply_join_candidate() and the direct nets[0] assignment in
 * wifi_prov_start()).
 *
 * 2026-08-20, web-GUI-only static-IP addition: also applies s_wifi.ip_mode to
 * the STA netif, BEFORE returning to every caller's subsequent
 * esp_wifi_connect() -- start_sta_join(), do_rescan_tick(), and
 * wifi_prov_start()'s own initial-config branch all call this and only then
 * call/trigger esp_wifi_connect() (the latter via WIFI_EVENT_STA_START once
 * esp_wifi_start() runs). ESP-IDF's own static-IP examples set this up
 * BEFORE the STA associates, not after -- doing it here, inside the one
 * function every join path already funnels through, is what makes that
 * ordering automatic instead of something each call site has to remember.
 *
 * KNOWN L2/L3 GAP, still true: 802.11 association does not depend on L3
 * correctness. A wrong-but-well-formed static config (bad gateway, wrong
 * subnet) still lets the join reach WIFI_PROV_STATE_CONNECTED -- esp_netif
 * fires IP_EVENT_STA_GOT_IP locally once a static IP is set and the link
 * associates, it does not wait on a DHCP handshake that would otherwise
 * time out and let ap_fallback_timer notice a failure. This module cannot
 * make GOT_IP itself prove reachability -- that would need an active probe
 * (ARP/ping the gateway) this file doesn't have the dependencies for.
 *
 * 2026-08-21 FIX (TODO.md section 1's "known gap"): what changed is what
 * do_ev_got_ip() DOES with an unconfirmed static GOT_IP -- it no longer
 * drops the fallback AP on trust alone. See s_wifi.static_ip_confirmed's
 * comment: the AP now stays up alongside the (possibly-bad) static join
 * until an actual HTTP request arrives addressed to the static IP itself,
 * proving something on the LAN can actually reach it. A bad static config
 * therefore now self-heals to "AP still up, reachable, no power-cycle
 * needed" instead of the old "reports connected, actually stranded until a
 * saved network rejoins or someone power-cycles it." A GOOD static config
 * still ends up STA-only, just one HTTP round-trip later than before. */
esp_err_t apply_sta_config(const char *ssid, const char *password)
{
    wifi_config_t sta_cfg = { 0 };
    strncpy((char *)sta_cfg.sta.ssid, ssid, sizeof(sta_cfg.sta.ssid) - 1);
    strncpy((char *)sta_cfg.sta.password, password, sizeof(sta_cfg.sta.password) - 1);
    /* LOW-5: WPA2 minimum (a rogue AP advertising the saved SSID as WPA/TKIP
     * is refused; WPA2-PSK-only home APs still match), PMF capable but not
     * required so WPA3/PMF APs negotiate it. */
    sta_cfg.sta.threshold.authmode = strlen(password) > 0 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    sta_cfg.sta.pmf_cfg.capable = true;
    sta_cfg.sta.pmf_cfg.required = false;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
    if (err != ESP_OK) {
        /* The driver refused (a try is running: ESP_ERR_WIFI_STATE). Nothing below may change either: the IP
         * setup goes together with the credentials the driver accepted. */
        ESP_LOGW(WIFI_PROV_TAG, "esp_wifi_set_config(STA) failed: %s", esp_err_to_name(err));
        return err;
    }

    if (!s_wifi.sta_netif) {
        return ESP_OK;
    }
    if (s_wifi.ip_mode == WIFI_PROV_IP_MODE_STATIC) {
        esp_ip4_addr_t ip, netmask, gw;
        if (parse_ipv4(s_wifi.static_ip, &ip) && parse_ipv4(s_wifi.static_netmask, &netmask) &&
            parse_ipv4(s_wifi.static_gateway, &gw)) {
            esp_err_t dhcp_err = esp_netif_dhcpc_stop(s_wifi.sta_netif);
            if (dhcp_err != ESP_OK && dhcp_err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
                ESP_LOGW(WIFI_PROV_TAG, "esp_netif_dhcpc_stop failed: %s", esp_err_to_name(dhcp_err));
            }
            esp_netif_ip_info_t ip_info = { .ip = ip, .netmask = netmask, .gw = gw };
            esp_err_t set_err = esp_netif_set_ip_info(s_wifi.sta_netif, &ip_info);
            if (set_err != ESP_OK) {
                ESP_LOGE(WIFI_PROV_TAG, "esp_netif_set_ip_info failed: %s -- static IP not applied for this join",
                         esp_err_to_name(set_err));
            }
            /* DNS: with the DHCP client stopped nothing else supplies a
             * resolver. Primary = configured dns, else the gateway (the
             * common home-router case); backup = dns2, else the same address
             * as MAIN, so a previously configured dns2 cannot linger. */
            esp_netif_dns_info_t dns_info = { 0 };
            dns_info.ip.type = ESP_IPADDR_TYPE_V4;
            esp_ip4_addr_t dns_addr;
            dns_info.ip.u_addr.ip4.addr = (parse_ipv4(s_wifi.static_dns, &dns_addr) && dns_addr.addr) ? dns_addr.addr
                                                                                                      : gw.addr;
            esp_err_t dns_err = esp_netif_set_dns_info(s_wifi.sta_netif, ESP_NETIF_DNS_MAIN, &dns_info);
            if (dns_err != ESP_OK) {
                ESP_LOGW(WIFI_PROV_TAG, "esp_netif_set_dns_info(main) failed: %s", esp_err_to_name(dns_err));
            }
            /* esp_netif_set_dns_info() REFUSES 0.0.0.0 (ESP_IP_IS_ANY ->
             * ESP_ERR_ESP_NETIF_INVALID_PARAMS), so an unset dns2 cannot clear the
             * BACKUP slot by passing 0 -- the old backup would persist. Overwrite it
             * with MAIN instead: a duplicate resolver is harmless, a stale one is not. */
            esp_netif_dns_info_t dns2_info = { 0 };
            dns2_info.ip.type = ESP_IPADDR_TYPE_V4;
            dns2_info.ip.u_addr.ip4.addr = (parse_ipv4(s_wifi.static_dns2, &dns_addr) && dns_addr.addr)
                                               ? dns_addr.addr
                                               : dns_info.ip.u_addr.ip4.addr;
            dns_err = esp_netif_set_dns_info(s_wifi.sta_netif, ESP_NETIF_DNS_BACKUP, &dns2_info);
            if (dns_err != ESP_OK) {
                ESP_LOGW(WIFI_PROV_TAG, "esp_netif_set_dns_info(backup) failed: %s", esp_err_to_name(dns_err));
            }
        } else {
            /* Stored config that no longer parses (shouldn't happen --
             * wifi_prov_set_static_ip() validates before ever persisting
             * this -- but NVS is not immune to bit rot). Fail toward
             * reachability rather than an unconfigured/zero IP. */
            ESP_LOGE(WIFI_PROV_TAG, "stored static IP config failed to parse -- falling back to DHCP for this join");
            esp_netif_dhcpc_start(s_wifi.sta_netif);
        }
    } else {
        esp_err_t dhcp_err = esp_netif_dhcpc_start(s_wifi.sta_netif);
        if (dhcp_err != ESP_OK && dhcp_err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) {
            ESP_LOGW(WIFI_PROV_TAG, "esp_netif_dhcpc_start failed: %s", esp_err_to_name(dhcp_err));
        }
    }
    return ESP_OK;
}

/* Selects which saved network to attempt next and configures the STA driver
 * for it (active_ssid/active_password + apply_sta_config()). Only called
 * from home-mode join paths (start_sta_join() and the disconnect branch of
 * on_wifi_event()) where s_wifi.saved_nets.count > 0 is already guaranteed
 * by the caller.
 *
 * Tie-break policy (2026-08-13, TODO.md 8.4): scan first and prefer the
 * HIGHEST-RSSI saved network actually in range. Iterating the saved list in
 * order and only replacing the current best on a STRICT improvement means
 * equal RSSI favors the earlier entry in the saved list -- list order is a
 * secondary preference, applied automatically by this iteration order rather
 * than as an explicit second comparison. If the scan finds NONE of the saved
 * SSIDs in range (scan failed, everything out of range, or a saved network is
 * hidden and doesn't show up in an active scan), fall back to the saved list
 * in order starting at index 0 -- today's effective single-network behavior,
 * generalized. This never blocks or skips connecting just because the scan
 * came up empty of matches.
 *
 * 2026-08-19, TODO.md 10.14 Phase 4 -- the CAUTION that used to stand here is
 * RESOLVED, and the resolution is worth stating because it was the single
 * largest reason this function was left half-finished by TODO.md 8.4. The old
 * warning was: this does a genuinely blocking scan, and on_wifi_event() runs
 * on the Wi-Fi driver's own default-event-loop task, so a disconnect-triggered
 * reconnect stalled the driver's event processing for the scan's duration.
 * That can no longer happen: on_wifi_event() does nothing but post a command
 * now, and this function only ever runs on owner_task(), a task of this
 * module's own whose whole job is to be the thing that blocks. A scan here
 * delays other *Wi-Fi commands* (intended -- they contend for one radio), not
 * the driver's event delivery.
 *
 * It calls do_scan() rather than the public wifi_prov_scan() for the deadlock
 * reason given at do_scan()'s forward declaration. */
/* True only after the whole handshake: the station netif goes up on WIFI_EVENT_STA_CONNECTED and down on
 * STA_DISCONNECTED. esp_wifi_sta_get_ap_info() alone is not enough: it answers ESP_OK from the start of
 * authentication on (ieee80211_mlme_connect_bss sets the bss), and with a static IP the address is always there. */
bool sta_associated(void)
{
    wifi_ap_record_t ap = { 0 };
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK && esp_netif_is_netif_up(s_wifi.sta_netif);
}

/* ---- The current attempt -------------------------------------------------------------------------------
 * See wifi_attempt_t. Nothing below changes s_wifi.att except attempt_begin() (after the driver confirmed the new
 * configuration) and the small marks live/rejects. */

/* Disconnect events seen by on_wifi_event() (event-loop task writes, owner reads). The owner snapshots it before
 * esp_wifi_disconnect() and waits for it to move: that is the driver saying the try is over. */
static volatile uint32_t s_disc_events;

static bool attempt_same(const char *ssid, const char *pw)
{
    return s_wifi.att.no != 0 && strcmp(s_wifi.att.ssid, ssid) == 0 && strcmp(s_wifi.att.password, pw) == 0 &&
           s_wifi.att.static_ip == (s_wifi.ip_mode == WIFI_PROV_IP_MODE_STATIC);
}

/* The driver refuses a new configuration while a try runs (ESP_ERR_WIFI_STATE; the scan phase counts) and ignores
 * esp_wifi_connect() while associated. So: end the try, then wait (bounded) for its DISCONNECTED event. The event
 * is tagged with the attempt that is still current and therefore never decides anything afterwards. */
static void attempt_end_try(bool force)
{
    /* Known gap (L1, accepted): the driver gives its events no number; the number is read when the event loop runs
     * our handler, and the wait below makes that the number of the try being ended. It fails only if the default event
     * loop is stuck for more than the wait (2 s); our handlers never block, so only IDF's own work could do it. The
     * cost then is one late event taken for the new try, and a typo may be stored after a 'proven' link. Hardening
     * considered and left out: the driver offers no way to tell the old link from the new one. */
    if (!force && !s_wifi.att.live && !sta_associated()) {
        return;
    }
    uint32_t seen = s_disc_events;
    esp_wifi_disconnect();
    for (int i = 0; i < WIFI_END_TRY_WAIT_STEPS && s_disc_events == seen; i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    s_wifi.att.live = false;
}

void attempt_connect(void)
{
    s_wifi.att.live = true;
    esp_wifi_connect();
}

/* Make the driver use these credentials and name them in the record, or leave both exactly as they were. */
static bool attempt_begin(uint8_t src, int stored_idx, const char *ssid, const char *pw, bool visible)
{
    if (attempt_same(ssid, pw)) {
        /* The driver already has them: leave a running try alone. */
        s_wifi.att.src = src;
        s_wifi.att.stored_idx = (uint8_t)(stored_idx < 0 ? 0 : stored_idx);
        s_wifi.att.visible = visible;
        return true;
    }
    attempt_end_try(false);
    esp_err_t err = apply_sta_config(ssid, pw);
    if (err != ESP_OK) {
        attempt_end_try(true); /* a try we did not know about is running: end it, then ask again */
        err = apply_sta_config(ssid, pw);
    }
    if (err != ESP_OK) {
        ESP_LOGW(WIFI_PROV_TAG, "the driver refused the new credentials (%s) -- the old ones stay in use", esp_err_to_name(err));
        return false;
    }
    uint16_t no = (uint16_t)(s_wifi.att.no + 1);
    if (no == 0) {
        no = 1;
    }
    s_wifi.att.src = src;
    s_wifi.att.stored_idx = (uint8_t)(stored_idx < 0 ? 0 : stored_idx);
    s_wifi.att.static_ip = (s_wifi.ip_mode == WIFI_PROV_IP_MODE_STATIC);
    s_wifi.att.visible = visible;
    s_wifi.att.live = false;
    s_wifi.drop_grace = 0;
    s_wifi.att.rejects = 0;
    s_wifi.att.born_tick = s_wifi.tick_no;
    strncpy(s_wifi.att.ssid, ssid, sizeof(s_wifi.att.ssid) - 1);
    s_wifi.att.ssid[sizeof(s_wifi.att.ssid) - 1] = '\0';
    strncpy(s_wifi.att.password, pw, sizeof(s_wifi.att.password) - 1);
    s_wifi.att.password[sizeof(s_wifi.att.password) - 1] = '\0';
    s_wifi.att.no = no; /* last: events posted from now on carry the new number */
    s_wifi.lease_wait_ticks = 0;
    return true;
}

/* The IP setup (DHCP/static) changed: the driver must take it together with the same credentials, so the record is
 * written again (a new attempt number: what arrives from the old setup decides nothing). */
void attempt_reapply_ip(void)
{
    if (s_wifi.att.no == 0) {
        return;
    }
    char ssid[WIFI_PROV_SSID_MAX_LEN + 1];
    char pw[WIFI_PROV_PASSWORD_MAX_LEN + 1];
    strcpy(ssid, s_wifi.att.ssid);
    strcpy(pw, s_wifi.att.password);
    uint8_t src = s_wifi.att.src;
    uint8_t idx = s_wifi.att.stored_idx;
    bool vis = s_wifi.att.visible;
    bool active = s_wifi.state == WIFI_PROV_STATE_CONNECTED || s_wifi.state == WIFI_PROV_STATE_CONNECTING ||
                  s_wifi.state == WIFI_PROV_STATE_RECONNECTING;
    s_wifi.att.static_ip = !(s_wifi.ip_mode == WIFI_PROV_IP_MODE_STATIC); /* the next begin must write it again */
    if (s_wifi.mode != WIFI_PROV_MODE_HOME) {
        return; /* AP mode: the station is not in use; the next join applies the new setup */
    }
    if (attempt_begin(src, idx, ssid, pw, vis) && active) {
        /* The disconnect of the old link carries the old number and is ignored, so leave CONNECTED here. */
        s_wifi.state = WIFI_PROV_STATE_RECONNECTING;
        if (!s_wifi.ap_fallback_active) {
            start_ap_fallback_timer();
        }
        attempt_connect();
    }
    wifi_prov_note_sync();
}

/* ---- network history (failed since it last worked, last working) ---- */
static uint8_t hist_mask(void)
{
    if (s_wifi.hist.count > s_wifi.saved_nets.count) {
        s_wifi.hist.failed_mask = 0;
        s_wifi.hist.count = s_wifi.saved_nets.count; /* failures from now on count again */
        return 0; /* entries were removed behind our back (a downgrade in between): the bits mean nothing */
    }
    return (uint8_t)(s_wifi.hist.failed_mask & ((1u << s_wifi.saved_nets.count) - 1u));
}

static void hist_persist(void)
{
    esp_err_t err = nvs_save_history();
    if (err != ESP_OK) {
        ESP_LOGW(WIFI_PROV_TAG, "network history not saved: %s", esp_err_to_name(err));
    }
}

static int saved_index_of(const char *ssid)
{
    for (uint8_t i = 0; i < s_wifi.saved_nets.count; i++) {
        if (strcmp(s_wifi.saved_nets.nets[i].ssid, ssid) == 0) {
            return i;
        }
    }
    return -1;
}

static void hist_mark_failed(int idx)
{
    if (idx < 0) {
        return;
    }
    uint8_t m = hist_mask();
    if (m & (1u << idx)) {
        return;
    }
    s_wifi.hist.failed_mask = (uint8_t)(m | (1u << idx));
    /* RAM only: a router outage walks through every entry each 30 s, and that must never reach flash. The mask is
     * written when a link is proven (hist_mark_worked), which is when it means something. */
}

static void hist_mark_worked(const char *ssid)
{
    int idx = saved_index_of(ssid);
    uint8_t m = hist_mask();
    if (idx >= 0) {
        m = (uint8_t)(m & ~(1u << idx));
    }
    s_wifi.hist.failed_mask = m;
    strncpy(s_wifi.hist.last_good, ssid, sizeof(s_wifi.hist.last_good) - 1);
    s_wifi.hist.last_good[sizeof(s_wifi.hist.last_good) - 1] = '\0';
    hist_persist();
}

/* The saved list changed shape (an entry forgotten): the indices in the mask moved. */
void wifi_prov_hist_note_changed(void)
{
    s_wifi.hist.failed_mask = 0;
    if (saved_index_of(s_wifi.hist.last_good) < 0) {
        s_wifi.hist.last_good[0] = '\0';
    }
    hist_persist();
}

/* The stored side of a pick. Order: entries that did not fail since they last worked come first; among them the last
 * working network, then the strongest one a scan lists (list order breaks ties), then (nothing listed: hidden
 * networks never show up in a scan) one entry per call in list order. When every entry has failed, all get another
 * turn. */
static void select_and_apply_join_candidate(void)
{
    if (s_wifi.saved_nets.count == 0) {
        return;
    }
    if (s_wifi.pending_valid && s_wifi.pending_turn_new) {
        /* The operator just submitted this network (maybe a new password, maybe a hidden name no scan lists):
         * try exactly it. Nothing stored is touched until a proven link with it. */
        if (attempt_begin(WIFI_ATT_PENDING, -1, s_wifi.pending_ssid, s_wifi.pending_password, false)) {
            wifi_prov_note_sync();
        }
        return;
    }

    uint8_t all = (uint8_t)((1u << s_wifi.saved_nets.count) - 1u);
    uint8_t failed = hist_mask();
    if (failed == all) {
        failed = 0; /* all failed since they last worked: everyone gets a new turn (RAM only, see hist_mark_failed) */
        s_wifi.hist.failed_mask = 0;
    }

    static EXT_RAM_BSS_ATTR wifi_prov_scan_result_t scan_results[20];
    size_t scan_count = 0;
    esp_err_t scan_err = do_scan(scan_results, sizeof(scan_results) / sizeof(scan_results[0]), &scan_count);
    if (scan_err != ESP_OK) {
        if (scan_err != ESP_ERR_NOT_SUPPORTED) {
            ESP_LOGW(WIFI_PROV_TAG, "auto-join scan failed: %s -- falling back to saved-list order", esp_err_to_name(scan_err));
        }
        scan_count = 0;
    }
    int last_idx = saved_index_of(s_wifi.hist.last_good);
    int best_idx = -1;
    bool best_visible = false;
    int8_t best_rssi = INT8_MIN;
    for (uint8_t i = 0; i < s_wifi.saved_nets.count; i++) {
        /* L3: the last working network is tried again on every second tick even when it is marked failed: it was
         * marked while the router was away, and a short outage must not cost a turn of every other entry. */
        if ((failed & (1u << i)) && !((int)i == last_idx && (s_wifi.tick_no & 1u) == 0u)) {
            continue;
        }
        for (size_t s = 0; s < scan_count; s++) {
            if (strcmp(scan_results[s].ssid, s_wifi.saved_nets.nets[i].ssid) != 0) {
                continue;
            }
            if ((int)i == last_idx) {
                best_idx = i;
                best_rssi = INT8_MAX; /* the last working network wins whenever it is listed */
                best_visible = true;
            } else if (best_idx < 0 || (scan_results[s].rssi > best_rssi)) {
                best_idx = i;
                best_rssi = scan_results[s].rssi;
                best_visible = true;
            }
            break;
        }
    }
    if (best_idx < 0) {
        /* Nothing that did not fail is listed (hidden networks, or the router is away): walk the entries that did
         * not fail, the last working network first, one per call; start_sta_join() restarts the walk. */
        int order[WIFI_PROV_MAX_SAVED_NETWORKS];
        int n = 0;
        for (uint8_t i = 0; i < s_wifi.saved_nets.count; i++) {
            if (!(failed & (1u << i)) && (int)i != last_idx) {
                order[n++] = i;
            }
        }
        if (last_idx >= 0 && (n == 0 || (s_wifi.rotate_idx & 1u) == 0u)) {
            best_idx = last_idx; /* L3: first, and again every second try, failed mark or not (a short outage set it) */
        } else {
            /* n >= 1: with no last working network, not every entry failed (cleared above) */
            best_idx = order[(last_idx >= 0 ? (s_wifi.rotate_idx >> 1) : s_wifi.rotate_idx) % n];
        }
        s_wifi.rotate_idx++;
    }
    if (attempt_begin(WIFI_ATT_STORED, best_idx, s_wifi.saved_nets.nets[best_idx].ssid,
                      s_wifi.saved_nets.nets[best_idx].password, best_visible)) {
        wifi_prov_note_sync();
    }
}

/* Boot, before the driver runs (no scan possible): the last working network, else the first entry that did not fail
 * since it last worked, else the first. The history is persisted, so a dead entry a typo left in the list does not
 * come first again after every reboot. */
void wifi_prov_boot_attempt(void)
{
    if (s_wifi.saved_nets.count == 0) {
        return;
    }
    uint8_t failed = hist_mask();
    int idx = saved_index_of(s_wifi.hist.last_good);
    if (idx < 0 || (failed & (1u << idx))) {
        idx = 0;
        for (uint8_t i = 0; i < s_wifi.saved_nets.count; i++) {
            if (!(failed & (1u << i))) {
                idx = i;
                break;
            }
        }
    }
    (void)attempt_begin(WIFI_ATT_STORED, idx, s_wifi.saved_nets.nets[idx].ssid, s_wifi.saved_nets.nets[idx].password,
                        false);
}

/* The join note the page shows, derived from the record and the pending submission (one function, so the text
 * cannot disagree with what the driver is doing). Runs on owner_task(). */
void wifi_prov_note_sync(void)
{
    uint8_t n = s_wifi.join_note;
    if (s_wifi.pending_valid) {
        if (s_wifi.pending_first) {
            n = WIFI_PROV_JOIN_NOTE_NONE; /* nothing older exists to compare with */
        } else {
            n = s_wifi.att.src == WIFI_ATT_PENDING ? WIFI_PROV_JOIN_NOTE_TRYING_NEW : WIFI_PROV_JOIN_NOTE_USING_OLD;
        }
    } else if (n == WIFI_PROV_JOIN_NOTE_TRYING_NEW || n == WIFI_PROV_JOIN_NOTE_USING_OLD) {
        n = WIFI_PROV_JOIN_NOTE_NONE;
    } else if (n == WIFI_PROV_JOIN_NOTE_REJECTED_FIRST && s_wifi.state == WIFI_PROV_STATE_CONNECTED) {
        n = WIFI_PROV_JOIN_NOTE_NONE; /* it joined after all: the refusals were a weak signal */
    } else if (n == WIFI_PROV_JOIN_NOTE_KEPT_OLD &&
               (s_wifi.state != WIFI_PROV_STATE_CONNECTED || s_wifi.att.src != WIFI_ATT_STORED)) {
        n = WIFI_PROV_JOIN_NOTE_NONE; /* "connected with the old password" ends with that link */
    } else if ((n == WIFI_PROV_JOIN_NOTE_REJECTED || n == WIFI_PROV_JOIN_NOTE_GAVE_UP) &&
               s_wifi.att.src != WIFI_ATT_STORED) {
        n = WIFI_PROV_JOIN_NOTE_NONE; /* "the old one is in use" only when the driver really uses it */
    }
    s_wifi.join_note = n;
}

/* A rescan tick finds the stored attempt still not connected after a full tick of trying: it failed since it last
 * worked, and another entry gets its turn (the last working network comes back first once all had one). */
static void judge_stored_attempt_before_switch(void)
{
    if (s_wifi.att.src != WIFI_ATT_STORED || s_wifi.state == WIFI_PROV_STATE_CONNECTED) {
        return;
    }
    if (s_wifi.att.born_tick != s_wifi.tick_no) {
        hist_mark_failed(saved_index_of(s_wifi.att.ssid)); /* it was begun before this tick and has not joined */
    }
}

/* 2026-09-29 owner decision, superseding the 2026-09-28 design below: the
 * bench found the 2026-09-28 "web auth ON -> ask http_auth_any_session_active()"
 * signal too broad -- it defers on ANY live session anywhere, including one
 * that has only ever been used over the home LAN (the PC's MCP tools hold an
 * admin session that way, never through the AP). A board that had rejoined
 * home Wi-Fi with 0 AP clients kept the fallback AP up indefinitely purely
 * because that LAN session existed. The owner's actual rule: "defer only for
 * a session that arrived through the AP, not any admin session."
 *
 * Three signals now, still chosen for honesty over convenience:
 *
 *   - Web auth ON: ask http_auth_any_ap_session_active() -- the AP-scoped
 *     sibling of the old signal, true only for a still-valid session whose
 *     via_ap tag says it was set at login over the SoftAP interface. (The
 *     via_ap field comment in web_auth_session.h used to describe this as
 *     "last used, not origin only", implying a session could roam between
 *     LAN and AP over its lifetime and have the tag track that -- review fix
 *     2026-09-29 round 2: http_auth_session_touch() (http_session_iface.c)
 *     refuses to touch a session at all when the request's client_ip doesn't
 *     exactly match the IP recorded at login, so a real session's via_ap tag
 *     in practice never actually changes after login; see that field's own,
 *     corrected comment.) Also passes wifi_prov_get_ap_client_count() > 0 as
 *     the `ap_station_present` argument -- consulted by that function only
 *     for a WEB_AUTH_TIMEOUT_NEVER_S session, so a single AP login under a
 *     never-expire policy can't pin the AP up forever after the device
 *     disconnects (see that function's own header comment). ALSO OR
 *     wifi_prov_get_ap_client_count() > 0 directly, even with auth on: a
 *     station physically associated to the AP radio but with no session yet
 *     may be mid-login (typing a password on the captive page) -- judgment
 *     call, made deliberately in the direction of never stranding a
 *     connecting operator over the more convenient early teardown. A
 *     LAN-only admin session with zero AP clients now correctly does NOT
 *     defer -- the actual bug fix.
 *   - Web auth OFF: unchanged from 2026-09-28 -- there is no session table to
 *     ask (nothing ever creates a session when auth is off), so the honest
 *     signal is still "is anything actually associated to the AP radio right
 *     now" (wifi_prov_get_ap_client_count(), esp_wifi_ap_get_sta_list(),
 *     already used by /status's ap_clients field).
 *
 * Runs on owner_task() only (called from do_ev_got_ip()/
 * do_confirm_static_reachable()/do_rescan_tick(), same as every other
 * function in this file) -- http_auth_any_ap_session_active() and
 * wifi_prov_get_ap_client_count() are both safe to call from any task
 * (neither touches s_wifi), so this adds no new cross-task hazard. */
static bool ap_teardown_should_defer(void)
{
    int ap_client_count = wifi_prov_get_ap_client_count();
    if (http_auth_policy_web_enabled()) {
        return http_auth_any_ap_session_active(ap_client_count > 0) || ap_client_count > 0;
    }
    return ap_client_count > 0;
}

/* Runs on owner_task(). Shared tail of "the station is confirmed joined (or
 * confirmed reachable) -- now decide whether the fallback AP can come down."
 * Used by do_ev_got_ip(), do_confirm_static_reachable(), and (2026-09-28
 * follow-up) reconcile_sta_state(): all three reach the same decision once
 * they've independently established "the link is actually up," and prior to
 * this follow-up only the first two ever acted on it -- see
 * reconcile_sta_state()'s call site below for the gap this closes.
 *
 * A STATIC join that hasn't yet been confirmed reachable at its configured
 * address is left alone entirely (same gate do_ev_got_ip() already applied);
 * otherwise this defers under the same ap_teardown_should_defer() policy
 * every other teardown path uses, or drops the AP and reverts to STA-only. */
static void try_drop_fallback_ap_after_join(void)
{
    if (s_wifi.ip_mode == WIFI_PROV_IP_MODE_STATIC && !s_wifi.static_ip_confirmed) {
        return;
    }
    /* Review fix (2026-09-28): nothing to tear down if the AP interface is
     * already down -- e.g. reconcile_sta_state() already dropped it and a
     * queued GOT_IP arrives afterward, or a brief blip healed before
     * do_ap_fallback_tick() ever raised the AP. Without this, a logged-in
     * session would set ap_pending_teardown (surfaced as "[AP kept up]" by
     * wifi_status_ui.c and by /status) for an AP that isn't running, and a
     * redundant esp_wifi_set_mode(STA) would follow. A failed get_mode falls
     * through to the original behavior. */
    wifi_mode_t cur_mode = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&cur_mode) == ESP_OK && cur_mode == WIFI_MODE_STA) {
        s_wifi.ap_pending_teardown = false;
        s_wifi.ap_fallback_active = false;
        return;
    }
    if (ap_teardown_should_defer()) {
        s_wifi.ap_pending_teardown = true;
        ESP_LOGI(WIFI_PROV_TAG,
                 "station joined but a user is logged in (or a client is on the AP) -- "
                 "keeping fallback AP up until they're gone");
        return;
    }
    ESP_LOGI(WIFI_PROV_TAG, "station joined, dropping fallback AP");
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        /* BW-02: AP is still up; keep the flags so the tick retries. */
        s_wifi.ap_pending_teardown = true;
        ESP_LOGE(WIFI_PROV_TAG, "esp_wifi_set_mode(STA) failed: %s -- will retry", esp_err_to_name(err));
        return;
    }
    s_wifi.ap_pending_teardown = false;
    s_wifi.ap_fallback_active = false;
}

void cancel_ap_fallback_timer(void)
{
    if (s_wifi.ap_fallback_timer) {
        /* esp_timer_stop on an already-stopped one-shot timer is a no-op
         * error we don't care about. */
        esp_timer_stop(s_wifi.ap_fallback_timer);
    }
}

/* ---- Ground-truth reconciliation ---------------------------------------
 *
 * 2026-08-20, bench-observed bug this exists to fix. After an AP -> home
 * switch (wifi_prov_set_mode(HOME) -> do_set_mode() -> start_sta_join()),
 * the station really did join and stayed joined -- the board answered
 * `GET http://192.168.1.156/api/status` with a 200 and a valid JSON body,
 * and the host ARP table mapped 192.168.1.156 to 1c-db-d4-92-f4-7c, the
 * board's STA MAC (its AP BSSID is ...:7d, i.e. STA = AP-1), so it held a
 * real DHCP lease on the LAN. Meanwhile this module reported
 * state=WIFI_PROV_STATE_RECONNECTING(4), sta_connected=false, sta_ip="",
 * rssi=-127, and stayed that way indefinitely (30+ s of polling).
 *
 * Mechanism, confirmed by reading the paths rather than guessing: state is
 * only ever set to WIFI_PROV_STATE_CONNECTED in do_ev_got_ip(), i.e. only
 * on IP_EVENT_STA_GOT_IP. A WIFI_EVENT_STA_DISCONNECTED that lands AFTER
 * that GOT_IP -- a queued retry/auth failure from the join attempt itself,
 * or the AP interface teardown do_ev_got_ip() performs with
 * esp_wifi_set_mode(WIFI_MODE_STA) -- runs do_ev_sta_disconnected(), which
 * unconditionally forces state back to RECONNECTING and calls
 * esp_wifi_connect(). Since the station never actually dropped, that
 * connect returns ESP_ERR_WIFI_CONN (already connected) and NO further
 * GOT_IP is ever generated, so nothing exists that can put the state back.
 * The bad state is then permanent, and it also re-arms the AP fallback
 * timer (which raises the AP again) and keeps do_rescan_tick() scanning
 * and re-connecting on a link that is fine.
 *
 * The repair is to stop trusting the event stream as the sole source of
 * truth. esp_wifi_sta_get_ap_info() (are we associated?) plus
 * esp_netif_get_ip_info() (do we hold a non-zero lease?) are authoritative
 * and do not depend on having caught, or not caught, any particular event.
 * Both helpers below run ONLY on owner_task() -- they are called from
 * do_*() bodies, never from an event handler or a caller thread, so the
 * file's "s_wifi has exactly one writer" rule is unchanged. */
static void link_proven(void);
static bool sta_link_is_live(int8_t *out_rssi, esp_netif_ip_info_t *out_ip_info)
{
    if (!s_wifi.sta_netif) {
        return false;
    }
    wifi_ap_record_t ap_info = { 0 };
    if (!sta_associated() || esp_wifi_sta_get_ap_info(&ap_info) != ESP_OK) {
        return false; /* not associated with anything */
    }
    esp_netif_ip_info_t ip_info = { 0 };
    if (esp_netif_get_ip_info(s_wifi.sta_netif, &ip_info) != ESP_OK || ip_info.ip.addr == 0) {
        return false; /* associated but no lease -- a join genuinely in progress */
    }
    if (out_rssi) {
        *out_rssi = ap_info.rssi;
    }
    if (out_ip_info) {
        *out_ip_info = ip_info;
    }
    return true;
}

/* Runs on owner_task(). Returns true if the station is demonstrably up
 * (association + non-zero IP), repairing s_wifi.state/sta_rssi if they
 * disagreed. Callers use the return value to decide whether a "recover the
 * link" action is needed at all.
 *
 * Coordinator review follow-up (2026-09-25): this is also the only place
 * left that notices a live station on a tick basis -- eec35084 removed
 * do_get_sta_ip()'s per-tick refresh of the cheap-read IP cache
 * (wifi_prov_get_cached_sta_ip_netmask()) in favor of a non-blocking read
 * from the LVGL task. If post_event() (wifi_prov.c) drops a queued GOT_IP
 * because the owner mailbox is full, reconcile_sta_state() is what next
 * notices the station is actually up and flips state back to CONNECTED --
 * but it never refreshed the IP cache itself, so a display could show
 * CONNECTED with a stale or empty IP indefinitely after a dropped event.
 * sta_link_is_live() already fetches ip_info to prove there's a lease;
 * reuse that same read here instead of calling esp_netif_get_ip_info()
 * again. */
/* Own frame (ip_info + two address strings) kept off the deepest owner path: it returns before the correction below runs. */
#ifdef _MSC_VER
#define WIFI_PROV_NOINLINE __declspec(noinline)
#else
#define WIFI_PROV_NOINLINE __attribute__((noinline))
#endif
static WIFI_PROV_NOINLINE bool reconcile_refresh_live(void)
{
    int8_t rssi = -127;
    esp_netif_ip_info_t ip_info = { 0 };
    if (!sta_link_is_live(&rssi, &ip_info)) {
        return false;
    }
    s_wifi.sta_rssi = rssi;
    char ip_str[16];
    char mask_str[16];
    esp_ip4addr_ntoa(&ip_info.ip, ip_str, (uint32_t)sizeof(ip_str));
    esp_ip4addr_ntoa(&ip_info.netmask, mask_str, (uint32_t)sizeof(mask_str));
    wifi_prov_update_sta_ip_cache(ip_str, mask_str);
    return true;
}

bool reconcile_sta_state(void)
{
    if (s_wifi.mode != WIFI_PROV_MODE_HOME) {
        return false; /* AP mode: the station is intentionally not in use */
    }
    if (!reconcile_refresh_live()) {
        return false;
    }
    if (s_wifi.state != WIFI_PROV_STATE_CONNECTED) {
        ESP_LOGW(WIFI_PROV_TAG,
                 "state said %d but the station is associated with a live IP -- correcting to CONNECTED",
                 (int)s_wifi.state);
        s_wifi.state = WIFI_PROV_STATE_CONNECTED;
        cancel_ap_fallback_timer();
        link_proven(); /* a dropped GOT_IP event must not lose a proven password */
        /* 2026-09-28 review follow-up: this is the "IP lost, then regained"
         * (or "a queued GOT_IP was dropped") path -- the only ground-truth
         * repair point in the file, per this function's own header comment.
         * Before this fix it repaired state/rssi/ip-cache but never revisited
         * the fallback AP, so a board that reconnected this way (rather than
         * via a fresh IP_EVENT_STA_GOT_IP) could sit APSTA with the fallback
         * AP up indefinitely even once the home link was solid again. Route
         * it through the same deferred-teardown decision GOT_IP itself uses
         * -- try_drop_fallback_ap_after_join() is a no-op past its static-IP
         * gate but otherwise defers/drops exactly as a normal reconnect
         * would. Mode is already confirmed HOME by the check at the top of
         * this function, so a deliberate operator AP/APSTA choice (mode ==
         * WIFI_PROV_MODE_AP) is never reachable here. */
        try_drop_fallback_ap_after_join();
    }
    return true;
}

/* Runs on owner_task(). The link is demonstrably up (associated and handshake done, an IP held) on the credentials
 * the current attempt names: remember it as the last network that worked and settle a pending submission. Called
 * from every place that moves the state to CONNECTED (the GOT_IP event and the ground-truth repair, so a dropped
 * event cannot lose a proven password: AUDIT5 L1) and from the rescan tick for a link that is up with something
 * still pending. The record is the only thing read: it names what the driver uses. */
static void link_proven(void)
{
    if (s_wifi.att.no == 0 || !sta_associated()) {
        return; /* an IP event with no association proves nothing */
    }
    s_wifi.att.rejects = 0;
    s_wifi.lease_wait_ticks = 0;
    s_wifi.att.live = true;
    if (s_wifi.pending_valid) {
        bool on_pending = strcmp(s_wifi.att.ssid, s_wifi.pending_ssid) == 0 &&
                          strcmp(s_wifi.att.password, s_wifi.pending_password) == 0;
        if (on_pending) {
            wifi_prov_commit_pending(); /* the new credentials really joined: only now do they become the stored set */
        } else {
            /* Up on the stored credentials: the new ones were not used. Say so instead of looking connected with them. */
            ESP_LOGW(WIFI_PROV_TAG, "connected with the stored credentials; the newly submitted ones were not confirmed");
            wifi_prov_drop_pending();
            s_wifi.join_note = WIFI_PROV_JOIN_NOTE_KEPT_OLD;
        }
    }
    hist_mark_worked(s_wifi.att.ssid);
    wifi_prov_note_sync();
}

/* Runs on owner_task(), posted for by ap_fallback_timer_cb() below (which runs
 * on the esp_timer service task and does nothing but post). */
void do_ap_fallback_tick(void)
{
    if (s_wifi.state == WIFI_PROV_STATE_CONNECTED) {
        return; /* reconnected before the timer fired */
    }
    /* 2026-08-20: and don't raise the AP over a state that merely LOOKS
     * unconnected -- same ground-truth check as do_rescan_tick(), for the
     * same reason (reconcile_sta_state()'s header). */
    if (reconcile_sta_state()) {
        return;
    }
    /* AUDIT5 MEDIUM-1: the submitted credentials did not land inside the timeout. That alone is not proof they are
     * wrong (the router may be restarting): keep them pending, but give the stored network its turn so the board
     * does not stay locked out if they are. The rescan tick alternates from here; a real rejection drops them at
     * once, and the time bound (WIFI_PENDING_MAX_TRIES) ends the trial. */
    if (s_wifi.pending_valid && !sta_associated()) {
        ESP_LOGW(WIFI_PROV_TAG, "join with the newly submitted credentials not confirmed -- trying the stored network");
        s_wifi.pending_turn_new = false;
        if (s_wifi.mode == WIFI_PROV_MODE_HOME && s_wifi.saved_nets.count > 0) {
            select_and_apply_join_candidate();
            attempt_connect();
        }
        wifi_prov_note_sync();
    }
    s_wifi.state = WIFI_PROV_STATE_RECONNECTING;
    /* 2026-09-28 review fix: if the AP is already running (boot join and
     * start_sta_join() both start in APSTA, and a deferred teardown leaves
     * it up), leave it alone -- re-running set_mode/apply_ap_config() on a
     * live AP is the same "re-apply to force clients to re-pick it up" move
     * do_set_ap_password() makes deliberately, and must not happen here as a
     * side effect of a timer. See s_wifi.ap_fallback_active's comment. */
    wifi_mode_t cur_mode = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&cur_mode) == ESP_OK && (cur_mode == WIFI_MODE_APSTA || cur_mode == WIFI_MODE_AP)) {
        ESP_LOGW(WIFI_PROV_TAG, "station join did not land within the timeout -- fallback AP already up, "
                                "retrying on the rescan cadence");
        s_wifi.ap_fallback_active = true;
        return;
    }
    ESP_LOGW(WIFI_PROV_TAG, "station join did not land within the timeout -- bringing the fallback AP up");
    /* Mode first, then config -- the current mode here can be STA-only (see
     * on_ip_event()), which does not include the AP interface; the same
     * ESP_ERR_WIFI_MODE ordering bug fixed in wifi_prov_start(). */
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err != ESP_OK) {
        ESP_LOGE(WIFI_PROV_TAG, "esp_wifi_set_mode(APSTA) failed: %s", esp_err_to_name(err));
        /* AUDIT_WIFI LOW-3: the timer is one-shot, so without a re-arm a
         * transient driver failure leaves the board with no AP and no further
         * fallback attempt until some unrelated event happens. Try again. */
        start_ap_fallback_timer();
    } else {
        apply_ap_config();
        s_wifi.ap_fallback_active = true;
    }
}

void ap_fallback_timer_cb(void *arg)
{
    (void)arg;
    post_event(CMD_TMR_AP_FALLBACK);
}

/* TODO.md 8.4: periodically look for a saved network while the board is
 * sitting in AP fallback that the OPERATOR did not choose -- i.e. mode is
 * still WIFI_PROV_MODE_HOME (a deliberate switch to WIFI_PROV_MODE_AP is
 * left alone; that AP is intentional, permanent, and this must never
 * second-guess it) but state isn't WIFI_PROV_STATE_CONNECTED, meaning
 * either no join has landed yet or a previous one dropped and is being
 * retried.
 *
 * 2026-08-19, Phase 4: this now runs on owner_task() (posted for by
 * rescan_timer_cb() below), not on the esp_timer service task. The original
 * reason this path existed at all -- "the timer service task is a safe place
 * to block on a scan, the Wi-Fi event-loop task is not" -- is subsumed by
 * there now being ONE task where every blocking Wi-Fi operation happens. The
 * periodic cadence is still worth keeping for its own sake (it re-picks a
 * better candidate rather than retrying the same one), so nothing about the
 * policy changed, only which task executes it. */
static bool s_connected_unassoc_seen; /* MED-1 debounce, owner task only */

void do_rescan_tick(void)
{
    /* 2026-09-28 owner request: home Wi-Fi already came back but the AP
     * teardown was deferred (do_ev_got_ip()/do_confirm_static_reachable())
     * because someone was logged in / a client was on the AP at that moment.
     * Reuse this same 30s cadence to recheck rather than adding a second
     * timer -- once nobody is logged in (or, with auth off, no client is
     * associated to the AP), complete the teardown that was put off. This
     * must run even though state == CONNECTED, which is why it is checked
     * and returned from before the early-return below that skips everything
     * else while connected. */
    /* AUDIT_WIFI MED-1: a STA_DISCONNECTED event dropped by post_event()'s
     * full 0-tick queue strands state at CONNECTED forever (the driver emits
     * ONE event and never reconnects on its own). Ground-truth check: if the
     * driver says we are not associated on two consecutive ticks (the
     * debounce, ~one rescan interval, so a momentary blip that its own event
     * is about to report is not double-handled), run the normal disconnect
     * handling. One static flag, no new task or buffer. */
    if (s_wifi.mode == WIFI_PROV_MODE_HOME && s_wifi.state == WIFI_PROV_STATE_CONNECTED &&
        s_wifi.saved_nets.count > 0) {
        wifi_ap_record_t ap_chk = { 0 };
        if (esp_wifi_sta_get_ap_info(&ap_chk) == ESP_OK) {
            if (s_wifi.pending_valid) {
                link_proven(); /* AUDIT5 L1: the link is up and something is still unsettled */
            }
        } else {
            s_wifi.att.live = false;
            if (s_connected_unassoc_seen) {
                s_connected_unassoc_seen = false;
                ESP_LOGW(WIFI_PROV_TAG, "state CONNECTED but station not associated -- missed disconnect event, "
                                        "running disconnect handling");
                do_ev_sta_disconnected(0);
            } else {
                s_connected_unassoc_seen = true;
            }
            return;
        }
    }
    s_connected_unassoc_seen = false;

    /* AUDIT_WIFI LOW-6 (wififx review): the deferred-teardown early return used
     * to run BEFORE the association ground-truth check above, so a missed
     * disconnect while the AP teardown was deferred was never noticed. */
    if (s_wifi.state == WIFI_PROV_STATE_CONNECTED && s_wifi.ap_pending_teardown) {
        if (ap_teardown_should_defer()) {
            return; /* still logged in / still a client on the AP -- try again next tick */
        }
        ESP_LOGI(WIFI_PROV_TAG, "no user logged in (or no AP client) any more -- dropping deferred fallback AP");
        esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
        if (err != ESP_OK) {
            /* BW-02: keep pending so the next tick retries. */
            ESP_LOGE(WIFI_PROV_TAG, "esp_wifi_set_mode(STA) failed: %s -- will retry", esp_err_to_name(err));
            return;
        }
        s_wifi.ap_pending_teardown = false;
        s_wifi.ap_fallback_active = false;
        return;
    }

    if (s_wifi.mode != WIFI_PROV_MODE_HOME || s_wifi.state == WIFI_PROV_STATE_CONNECTED ||
        s_wifi.saved_nets.count == 0) {
        return;
    }
    /* 2026-08-20: second half of the fix described at reconcile_sta_state().
     * Suppressing the one known bad event path is not enough -- ANY missed or
     * mis-ordered event could leave state disagreeing with the radio, and
     * nothing else in this file ever re-checks. This periodic tick is the
     * natural self-heal point: if the station is in fact associated with a
     * live IP, repair the state and skip the retry entirely rather than
     * scanning and re-connecting a link that is already up. */
    if (reconcile_sta_state()) {
        return;
    }
    if (sta_associated() && s_wifi.lease_wait_ticks < WIFI_LEASE_WAIT_MAX_TICKS) {
        s_wifi.lease_wait_ticks++; /* associated, the lease is on its way: do not change credentials under it */
        return;
    }
    if (s_wifi.pending_valid) {
        if (!s_wifi.ap_fallback_active) {
            return; /* the submitted network's own timeout window is still running */
        }
        if (++s_wifi.pending_tries > WIFI_PENDING_MAX_TRIES) {
            ESP_LOGW(WIFI_PROV_TAG, "the newly submitted credentials never joined within the bound -- dropped");
            wifi_prov_drop_pending();
            s_wifi.join_note = s_wifi.pending_first ? WIFI_PROV_JOIN_NOTE_NONE : WIFI_PROV_JOIN_NOTE_GAVE_UP;
        } else {
            s_wifi.pending_turn_new = !s_wifi.pending_turn_new; /* alternate: neither side can lock the other out */
        }
    }
    if (s_wifi.drop_grace > 0 && s_wifi.att.src == WIFI_ATT_STORED && !s_wifi.pending_valid) {
        s_wifi.drop_grace--; /* L4: a tick in the first seconds after a short drop is not a verdict on the network */
        attempt_connect();
        wifi_prov_note_sync();
        return;
    }
    s_wifi.tick_no++;
    judge_stored_attempt_before_switch();
    ESP_LOGI(WIFI_PROV_TAG, "periodic rescan: looking for a saved network while in AP fallback");
    select_and_apply_join_candidate();
    attempt_connect();
    wifi_prov_note_sync();
}

void rescan_timer_cb(void *arg)
{
    (void)arg;
    post_event(CMD_TMR_RESCAN);
}

void start_ap_fallback_timer(void)
{
    if (!s_wifi.ap_fallback_timer) {
        return;
    }
    cancel_ap_fallback_timer();
    esp_err_t err =
        esp_timer_start_once(s_wifi.ap_fallback_timer, (uint64_t)WIFI_STA_CONNECT_TIMEOUT_MS * 1000);
    if (err != ESP_OK) {
        ESP_LOGE(WIFI_PROV_TAG, "esp_timer_start_once failed: %s", esp_err_to_name(err));
    }
}

/* Common to wifi_prov_add_network() and wifi_prov_set_mode(HOME): starts (or
 * restarts) a station join attempt, AP staying up alongside it until the
 * join is confirmed. Only meaningful when s_wifi.saved_nets.count > 0 already
 * and mode is already WIFI_PROV_MODE_HOME -- callers are responsible for
 * having gotten there first. This is the "don't strand the phone" guarantee:
 * the AP is never torn down before IP_EVENT_STA_GOT_IP confirms the join
 * actually worked. Picks which saved network to try via
 * select_and_apply_join_candidate()'s scan-based tie-break -- see that
 * function's comment for the policy and the blocking-scan caveat. */
void start_sta_join(void)
{
    /* AUDIT5FIX-R2: select_and_apply_join_candidate() ends whatever try is running (and waits for the driver's
     * disconnect event) before it changes the configuration, so the old link can never be kept under credentials
     * the record does not name. The mode first: the station interface must exist for set_config. */
    esp_err_t mode_err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (mode_err != ESP_OK) {
        ESP_LOGE(WIFI_PROV_TAG, "esp_wifi_set_mode(APSTA) failed: %s", esp_err_to_name(mode_err));
    }
    s_wifi.rotate_idx = 0;
    select_and_apply_join_candidate();
    cancel_ap_fallback_timer();
    /* Operator-initiated join: fast immediate retries again for this
     * attempt's own timeout window (see s_wifi.ap_fallback_active). */
    s_wifi.ap_fallback_active = false;
    s_wifi.state = WIFI_PROV_STATE_CONNECTING;
    start_ap_fallback_timer();
    attempt_connect();
    wifi_prov_note_sync();
}

/* ---- Event handlers ----------------------------------------------------
 * The two esp_event handlers below run on the default event loop's own task,
 * and the two esp_timer callbacks above run on the timer service task. As of
 * 2026-08-19 (TODO.md 10.14 Phase 4) NONE of the four touches s_wifi: each is
 * a single post_event() call, and the real work happens in the do_*() bodies
 * here, on owner_task(). That is the whole point of Phase 4 -- with these left
 * mutating state directly, "s_wifi has one writer" would have been false no
 * matter what the public API did.
 *
 * Nothing in any of this touches kiln_io/safety_link (unchanged requirement,
 * see this module's header). */

/* Runs on owner_task(). */
void do_ev_sta_start(void)
{
    if (s_wifi.saved_nets.count > 0 && s_wifi.mode == WIFI_PROV_MODE_HOME) {
        attempt_connect();
    }
}

/* Runs on owner_task(). */
/* Router refusals that mean "the credentials are wrong", as opposed to "not there / out of range / link lost"
 * (NO_AP_FOUND, BEACON_TIMEOUT, ASSOC_LEAVE, ... must never discard a new password). 15 and 204 are also what one
 * lost handshake on a weak signal looks like, and 202 is any refusal that is not a timeout (router full, steering),
 * which is why a password counts as refused only at WIFI_REJECTS_TO_REFUSE in a row. 210/211 (open/secured mismatch)
 * are refusals as well. 2 (AUTH_EXPIRE) is not: no answer to the first frame, before any password is used. A wrong password that some routers answer with silence is only
 * bounded by the time limit (WIFI_PENDING_MAX_TRIES). */
static bool disconnect_reason_is_rejection(int reason)
{
    switch (reason) {
    case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_GROUP_KEY_UPDATE_TIMEOUT:
    case WIFI_REASON_IE_IN_4WAY_DIFFERS:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case 210: /* NO_AP_FOUND_W_COMPATIBLE_SECURITY */
    case 211: /* NO_AP_FOUND_IN_AUTHMODE_THRESHOLD */
        return true;
    default:
        return false;
    }
}

void do_ev_sta_disconnected(int reason)
{
    do_ev_sta_disconnected_att(reason, s_wifi.att.no);
}

void do_ev_sta_disconnected_att(int reason, uint16_t att_no)
{
    {
        if (att_no != s_wifi.att.no) {
            /* Posted under an earlier attempt (for instance the disconnect that ended it): it says nothing about
             * the credentials the driver uses now. */
            ESP_LOGI(WIFI_PROV_TAG, "ignoring a disconnect (reason %d) of attempt %u; the current one is %u", reason,
                     (unsigned)att_no, (unsigned)s_wifi.att.no);
            return;
        }
        s_wifi.sta_rssi = -127; /* lost connection */
        if (s_wifi.mode == WIFI_PROV_MODE_AP) {
            return; /* not attempting station at all */
        }
        if (s_wifi.saved_nets.count == 0) {
            /* The last network was forgotten while its link was up (R3 random test): with the link gone the board
             * is unprovisioned again, not "connected". */
            s_wifi.att.live = false;
            s_wifi.state = WIFI_PROV_STATE_UNPROVISIONED;
            /* As at boot without a saved network: open the setup network now, or nobody could reach the board before a restart. */
            wifi_mode_t mode_now = WIFI_MODE_NULL;
            if (esp_wifi_get_mode(&mode_now) == ESP_OK && (mode_now == WIFI_MODE_APSTA || mode_now == WIFI_MODE_AP)) {
                return; /* already open: leave its clients alone */
            }
            if (esp_wifi_set_mode(WIFI_MODE_AP) == ESP_OK) {
                apply_ap_config();
            } else {
                start_ap_fallback_timer(); /* one more try, as after a failed join */
            }
            return;
        }
        /* 2026-08-20: a disconnect event is NOT proof the station is down.
         * See reconcile_sta_state()'s header for the bench evidence -- a
         * stale disconnect arriving after GOT_IP (queued join retry, or the
         * AP teardown do_ev_got_ip() does) used to pin state at RECONNECTING
         * forever on a link that was serving HTTP. Ask the driver instead:
         * if we are still associated AND still hold a lease, this event
         * describes something that already healed (or never applied to the
         * current association), so leave the working link alone. Touching
         * the radio here would be actively harmful -- esp_wifi_connect() on
         * an established link just returns ESP_ERR_WIFI_CONN, and the
         * fallback-timer re-arm below would raise the AP for no reason. */
        if (reconcile_sta_state()) {
            ESP_LOGI(WIFI_PROV_TAG, "ignoring stale STA disconnect -- association and IP are both still live");
            return;
        }
        s_wifi.att.live = false; /* this try is over */
        if (!disconnect_reason_is_rejection(reason)) {
            s_wifi.att.rejects = 0;
            if (s_wifi.att.src == WIFI_ATT_PENDING) {
                s_wifi.pending_rejects = 0; /* "in a row": the router was not there, or the link was lost */
            }
        } else if (s_wifi.att.src == WIFI_ATT_PENDING && s_wifi.pending_valid &&
                   strcmp(s_wifi.att.ssid, s_wifi.pending_ssid) == 0 &&
                   strcmp(s_wifi.att.password, s_wifi.pending_password) == 0) {
            if (++s_wifi.pending_rejects >= WIFI_REJECTS_TO_REFUSE) {
                /* The router refused the new password three times in a row. Forget it and go back to the last
                 * network that worked. */
                ESP_LOGW(WIFI_PROV_TAG, "the router rejected the newly submitted credentials (reason %d) -- dropped", reason);
                bool first = s_wifi.pending_first;
                wifi_prov_drop_pending();
                s_wifi.join_note = first ? WIFI_PROV_JOIN_NOTE_REJECTED_FIRST : WIFI_PROV_JOIN_NOTE_REJECTED;
                select_and_apply_join_candidate();
            }
        } else if (s_wifi.att.src == WIFI_ATT_STORED && s_wifi.att.visible) {
            if (++s_wifi.att.rejects >= WIFI_REJECTS_TO_REFUSE) {
                hist_mark_failed(saved_index_of(s_wifi.att.ssid)); /* it failed since it last worked */
            }
        }
        bool was_connected = (s_wifi.state == WIFI_PROV_STATE_CONNECTED);
        if (was_connected && s_wifi.att.src == WIFI_ATT_STORED) {
            s_wifi.drop_grace = WIFI_DROP_GRACE_TICKS; /* L4: the network that just worked keeps its first tries */
        }
        s_wifi.state = was_connected ? WIFI_PROV_STATE_RECONNECTING : WIFI_PROV_STATE_CONNECTING;
        wifi_prov_note_sync(); /* L2: "connected with the old password" ends with that link */
        /* The station is really down, so a deferred AP teardown (which only
         * means anything while CONNECTED) is no longer pending; the next
         * GOT_IP re-decides it. */
        s_wifi.ap_pending_teardown = false;
        if (s_wifi.ap_fallback_active) {
            /* 2026-09-28 review fix: the fallback AP is already up and may
             * have clients on it. No immediate retry and no timer re-arm --
             * do_rescan_tick()'s 30 s cadence retries the join instead. See
             * s_wifi.ap_fallback_active's comment for why. */
            s_wifi.state = WIFI_PROV_STATE_RECONNECTING;
            ESP_LOGI(WIFI_PROV_TAG, "station disconnected while the fallback AP is up -- next join attempt on the "
                                    "rescan cadence");
            return;
        }
        ESP_LOGI(WIFI_PROV_TAG, "station disconnected, retrying join");
        /* Still deliberately NOT re-running select_and_apply_join_candidate()'s
         * scan-based tie-break here: a flapping link produces disconnect after
         * disconnect, and running a multi-second scan on each one would keep
         * the owner task -- and therefore every operator-initiated Wi-Fi
         * command behind it -- busy scanning instead of reconnecting. Retry
         * the SAME credentials (fast); let do_rescan_tick()'s fixed cadence
         * be the thing that re-picks a better candidate. (A refusal that just
         * dropped the pending password did re-pick, above.) */
        attempt_connect();
        if (!s_wifi.ap_fallback_timer) {
            return;
        }
        /* Only (re)arm the fallback timer if it isn't already counting down
         * from a previous disconnect -- esp_timer_start_once on an already
         * running timer returns ESP_ERR_INVALID_STATE, which is fine to
         * ignore, but re-arming would keep pushing the AP fallback out on a
         * flapping link instead of ever bringing it back. */
        esp_timer_start_once(s_wifi.ap_fallback_timer,
                              (uint64_t)WIFI_STA_CONNECT_TIMEOUT_MS * 1000);
    }
}

void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == WIFI_EVENT_STA_START) {
        post_event(CMD_EV_STA_START);
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = (const wifi_event_sta_disconnected_t *)data;
        post_event_arg(CMD_EV_STA_DISCONNECTED, d ? (int32_t)d->reason : 0);
        s_disc_events++; /* after the post: when the owner sees it move, the event is already tagged */
    }
}

/* Runs on owner_task(). */
void do_ev_got_ip(void)
{
    do_ev_got_ip_att(s_wifi.att.no);
}

void do_ev_got_ip_att(uint16_t att_no)
{
    if (att_no != s_wifi.att.no) {
        ESP_LOGI(WIFI_PROV_TAG, "ignoring an IP event of attempt %u; the current one is %u", (unsigned)att_no,
                 (unsigned)s_wifi.att.no);
        return;
    }
    if (!sta_associated()) {
        /* set_ip_info on a live link and a late event can outlive their link: an IP without a finished
         * association and handshake of this attempt is not a connection. */
        ESP_LOGI(WIFI_PROV_TAG, "ignoring an IP event: the station is not associated");
        return;
    }
    cancel_ap_fallback_timer();
    s_wifi.state = WIFI_PROV_STATE_CONNECTED;
    link_proven(); /* AUDIT5 MEDIUM-1: only an association with the new credentials makes them the stored ones */

    /* Arm SNTP now that the state has actually settled into CONNECTED
     * (the assignment immediately above, not merely the GOT_IP event this
     * function is handling) -- see time_sync.h's header comment for why
     * this is fully asynchronous and safe to call on owner_task(). SNTP
     * only needs outbound UDP, so this is deliberately NOT gated behind the
     * static-IP-confirmed check below: that check exists to protect the
     * fallback AP teardown decision, which SNTP has nothing to do with. */
    time_sync_notify_got_ip();

    /* Capture RSSI of the connected network */
    wifi_ap_record_t ap_info = {};
    if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
        s_wifi.sta_rssi = ap_info.rssi;
    }

    /* Review fix (2026-09-21, finding 4): refresh the cheap-read STA ip/
     * netmask cache right here on the GOT_IP event, on owner_task(), where
     * an esp_netif_get_ip_info() call is already cheap and expected -- this
     * is the "refresh on the GOT_IP event path" wifi_prov_get_cached_sta_ip_
     * netmask()'s header comment promises, so a login backoff classification
     * moments after a fresh join sees the new lease without any caller
     * having to block on the owner task for it. */
    if (s_wifi.sta_netif) {
        esp_netif_ip_info_t ip_info;
        if (esp_netif_get_ip_info(s_wifi.sta_netif, &ip_info) == ESP_OK) {
            char ip_str[16];
            char mask_str[16];
            esp_ip4addr_ntoa(&ip_info.ip, ip_str, (uint32_t)sizeof(ip_str));
            esp_ip4addr_ntoa(&ip_info.netmask, mask_str, (uint32_t)sizeof(mask_str));
            wifi_prov_update_sta_ip_cache(ip_str, mask_str);
        }
    }

    /* 2026-08-21 fix, TODO.md section 1: GOT_IP under a STATIC config proves
     * only L2 association, not that the configured gateway/subnet are
     * actually correct (see apply_sta_config()'s comment). Do NOT drop the
     * fallback AP on that alone -- stay APSTA until
     * wifi_prov_note_possible_static_reachability() posts
     * CMD_CONFIRM_STATIC_REACHABLE, proving a request actually reached this
     * board at the static address. Until then the AP is the ONLY thing
     * standing between a bad static config and a stranded operator, so it
     * must not be torn down here. */
    if (s_wifi.ip_mode == WIFI_PROV_IP_MODE_STATIC && !s_wifi.static_ip_confirmed) {
        ESP_LOGW(WIFI_PROV_TAG,
                 "static IP join reached L2 (GOT_IP) but is NOT YET CONFIRMED reachable -- "
                 "keeping the fallback AP up until a request arrives via %s",
                 s_wifi.static_ip);
        return;
    }

    /* 2026-09-28 owner request: never cut a logged-in operator off by
     * dropping the AP out from under them the instant home Wi-Fi comes back.
     * Deferred here means do_rescan_tick()'s existing 30s cadence retries
     * the teardown -- no new timer, no new task. (2026-09-28 follow-up:
     * factored into try_drop_fallback_ap_after_join(), shared with
     * do_confirm_static_reachable() and reconcile_sta_state().) */
    try_drop_fallback_ap_after_join();
}

/* Runs on owner_task(), posted for by wifi_prov_note_possible_static_
 * reachability() below. Idempotent: a second confirmation (e.g. two page
 * loads racing) is a harmless no-op once static_ip_confirmed is already
 * true. */
void do_confirm_static_reachable(void)
{
    if (s_wifi.ip_mode != WIFI_PROV_IP_MODE_STATIC || s_wifi.static_ip_confirmed) {
        return;
    }
    s_wifi.static_ip_confirmed = true;
    ESP_LOGI(WIFI_PROV_TAG, "static IP %s confirmed reachable by an incoming HTTP request -- dropping fallback AP",
             s_wifi.static_ip);
    if (s_wifi.state != WIFI_PROV_STATE_CONNECTED) {
        return; /* nothing to tear down -- state changed again since GOT_IP */
    }
    /* Same logged-in-user defer as do_ev_got_ip() above -- a static-IP join
     * reaching this function has already proven L3 reachability, but that is
     * an orthogonal condition to "is anyone logged in right now", and both
     * must hold before the AP actually comes down. (2026-09-28 follow-up:
     * shared with do_ev_got_ip() and reconcile_sta_state() via
     * try_drop_fallback_ap_after_join(); static_ip_confirmed is already true
     * by this point, so its gate is a no-op here.) */
    try_drop_fallback_ap_after_join();
}

/* True when this HTTP request arrived on the board's own SoftAP interface
 * rather than over the home network. Used to decide whether it is safe to
 * echo the AP password back (wifi_provision_http.c): a client already
 * associated to the AP necessarily knows that password, so showing it there
 * reveals nothing, while the same JSON served over the STA interface hands
 * it to every device on the house LAN.
 *
 * Compares the socket's LOCAL address, not the peer's -- the peer address
 * is whatever the client happens to have, whereas the local address is
 * which of the board's own interfaces accepted the connection, which is the
 * actual question. 192.168.4.1 is hardcoded for the same reason the
 * captive-portal DNS task hardcodes it, twenty lines further down: nothing
 * in this file ever calls esp_netif_set_ip_info(), so the SoftAP's address
 * is always esp_netif_create_default_wifi_ap()'s well-known default.
 *
 * Fails CLOSED -- a socket that cannot be inspected is reported as "not the
 * AP", so an unexpected error hides the password rather than leaking it. */
// Review fix (2026-09-29): CONFIG_LWIP_IPV6=y makes the httpd listener
// PF_INET6, so getsockname() on a request that actually arrived over IPv4
// (every AP client, and any plain-IPv4 LAN client) hands back an
// IPv4-mapped AF_INET6 address ("::ffff:192.168.4.1"), not a plain AF_INET
// one -- login_ip_scope.c documents the identical shape for getpeername()
// on this same listener. The original AF_INET-only check above therefore
// always took the "not AF_INET" branch on hardware and always returned
// false, silently no-opping both this function's caller
// (ap_teardown_should_defer() via http_auth_any_ap_session_active()/
// web_auth_table_set_via_ap()) and the `/status` `ap_password` field that
// gates on the same detector. Fixed by reading into a sockaddr_in6 (wide
// enough for either family, same pattern ota_http.c's
// ota_http_get_client_ip_checked() already uses for getpeername()) and
// handling both the plain-AF_INET case (a raw socket bound to an IPv4-only
// interface, kept for robustness) and the IPv4-mapped-AF_INET6 case via
// inet_ntop() plus a case-insensitive "::ffff:" prefix strip identical to
// login_ip_scope.c's strip_ipv4_mapped_prefix(), rather than depending on
// IN6_IS_ADDR_V4MAPPED (not confirmed available in this lwIP configuration,
// and this file also builds as part of the host test executable).
// Shared by wifi_prov_request_arrived_on_ap() and
// wifi_prov_note_possible_static_reachability() (2026-09-29 review fix): both
// need "what is sockfd's own local IPv4 address" and previously duplicated
// the getsockname()/inet_ntop() dance, with the static-reachability copy
// still reading into a plain sockaddr_in and so never seeing past the
// IPv4-mapped-AF_INET6 case documented above -- on CONFIG_LWIP_IPV6=y
// hardware that dropped the local address's family byte into what
// getsockname() actually treats as an AF_INET6 buffer, truncating the
// result to all-zero ("0.0.0.0") and permanently failing static_ip's
// comparison. Extracts the dotted-quad string into out_ip regardless of
// whether the socket is plain AF_INET or the mapped AF_INET6 shape, and
// fails closed (returns false, leaves out_ip untouched) on any error so
// every caller's existing fail-closed handling still applies unchanged.
static bool get_local_ipv4_string(int sockfd, char *out_ip, size_t out_ip_len)
{
    if (sockfd < 0) {
        return false;
    }
    struct sockaddr_in6 local_addr = { 0 };
    socklen_t addr_len = sizeof(local_addr);
    if (getsockname(sockfd, (struct sockaddr *)&local_addr, &addr_len) != 0) {
        return false;
    }
    if (local_addr.sin6_family == AF_INET) {
        const struct sockaddr_in *addr4 = (const struct sockaddr_in *)&local_addr;
        return inet_ntop(AF_INET, &addr4->sin_addr, out_ip, out_ip_len) != NULL;
    }
    if (local_addr.sin6_family != AF_INET6) {
        return false;
    }
    char formatted[46]; // INET6_ADDRSTRLEN
    if (!inet_ntop(AF_INET6, &local_addr.sin6_addr, formatted, sizeof(formatted))) {
        return false;
    }
    static const char prefix[] = "::ffff:";
    size_t prefix_len = sizeof(prefix) - 1;
    for (size_t i = 0; i < prefix_len; i++) {
        if (!formatted[i] || tolower((unsigned char)formatted[i]) != prefix[i]) {
            return false;
        }
    }
    size_t remain_len = strlen(formatted + prefix_len) + 1; // include NUL
    if (remain_len > out_ip_len) {
        return false;
    }
    memcpy(out_ip, formatted + prefix_len, remain_len);
    return true;
}

static bool sockaddr_is_ap_default_ip(int sockfd)
{
    char ip_str[16];
    if (!get_local_ipv4_string(sockfd, ip_str, sizeof(ip_str))) {
        return false;
    }
    return strcmp(ip_str, "192.168.4.1") == 0;
}

bool wifi_prov_request_arrived_on_ap(int sockfd)
{
    if (sockfd < 0) {
        return false;
    }
    return sockaddr_is_ap_default_ip(sockfd);
}

/* Public entry point for confirming a STATIC join is actually reachable --
 * called from wifi_provision_http.c's handlers with the fd of the socket
 * that just served a request. Deliberately does the getsockname()/string
 * compare HERE, on the caller's (http worker) thread, rather than posting
 * the raw fd across to owner_task(): the socket is only valid for the
 * duration of this one request, and by the time owner_task() got around to
 * it, httpd could have already closed or reused it. Reading s_wifi.ip_mode/
 * static_ip/static_ip_confirmed without the queue is the same convention
 * every other getter in this file already uses (e.g.
 * wifi_prov_get_static_ip()) -- s_wifi's "one writer" rule is about who
 * MUTATES it, not who may read a snapshot of a string field. Only the
 * actual mutation (do_confirm_static_reachable()) is funneled through
 * owner_task(). */
void wifi_prov_note_possible_static_reachability(int sockfd)
{
    if (sockfd < 0) {
        return;
    }
    if (s_wifi.ip_mode != WIFI_PROV_IP_MODE_STATIC || s_wifi.static_ip_confirmed) {
        return; /* nothing to confirm -- DHCP mode, or already confirmed */
    }
    char ip_str[16];
    if (!get_local_ipv4_string(sockfd, ip_str, sizeof(ip_str))) {
        return;
    }
    if (strcmp(ip_str, s_wifi.static_ip) != 0) {
        /* This request landed on some OTHER local address -- almost always
         * the fallback AP's own IP, which is still up precisely because
         * reachability isn't confirmed yet. That is not proof of anything
         * and must not be treated as confirmation. */
        return;
    }
    if (wifi_prov_ip_in_ap_subnet(ip_str)) {
        /* Review fix (2026-09-29, round 3): refuse to confirm a static IP
         * inside the fallback AP's own 192.168.4.0/24 subnet, even though it
         * matches s_wifi.static_ip exactly. wifi_prov_set_static_ip() now
         * refuses to WRITE such a value, but this guard is still needed for
         * one already sitting in NVS from before that refusal existed -- an
         * AP client's own request would otherwise "confirm" the AP's own
         * address as reachable and tear the AP down under itself. */
        return;
    }
    post_event(CMD_CONFIRM_STATIC_REACHABLE);
}

void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    if (id == IP_EVENT_STA_LOST_IP) {
        /* AUDIT_WIFI LOW-2: losing the lease with the association intact emits
         * no STA_DISCONNECTED. Run the normal disconnect handling, whose
         * reconcile_sta_state() ground-truth check ignores it if the lease is
         * in fact still held. */
        post_event(CMD_EV_STA_DISCONNECTED);
        return;
    }
    if (id != IP_EVENT_STA_GOT_IP) {
        return;
    }
    post_event(CMD_EV_GOT_IP);
}

/* Pure admission test for one captive-portal DNS datagram (WIFI_REVIEW_2026-10-09
 * MED-1). Kept separate from the socket loop so a host test can drive it.
 * Accepts only a plain standard query (QR=0, OPCODE=0) of at least a header's
 * length, from a source port other than 53 (two responders must never talk to
 * each other), whose source address is a station of the fallback AP's own
 * 192.168.4.0/24 subnet and not the AP's own address (no self-loop through
 * lwIP loopback). `src_addr_net` is the sender's IPv4 address in network byte
 * order, so its first byte in memory is the first octet on any endianness.
 * Anything else is dropped silently: the responder is a captive-portal
 * convenience for AP clients, never a LAN resolver. */
bool wifi_prov_dns_query_acceptable(const uint8_t *buf, int len, uint32_t src_addr_net, uint16_t src_port_host)
{
    if (!buf || len < 12) {
        return false;
    }
    if (buf[2] & 0x80) {
        return false; /* QR=1: a response, never answer one (ping-pong/reflection) */
    }
    if (((buf[2] >> 3) & 0x0F) != 0) {
        return false; /* OPCODE != QUERY */
    }
    if (src_port_host == 53) {
        return false;
    }
    const uint8_t *o = (const uint8_t *)&src_addr_net;
    if (!(o[0] == 192 && o[1] == 168 && o[2] == 4)) {
        return false; /* not an AP-subnet station */
    }
    if (o[3] == 0 || o[3] == 1 || o[3] == 255) {
        return false; /* network, the AP itself, broadcast */
    }
    return true;
}

/* ---- Captive-portal DNS hijack -------------------------------------------
 *
 * 2026-08-19, explicit user report: phones joining the fallback AP
 * associate at the radio layer (device log shows a clean "station ... join,
 * AID=1") but then disassociate themselves ~30-40s later (802.11 reason 8,
 * station-initiated) in a repeating join/leave loop -- and never reach the
 * board's setup page. This matches WIFI_PROVISIONING.md's own "What's still
 * open" list, which already named the root cause: "No captive portal. A
 * phone joining the fallback AP has to browse to the board's address;
 * nothing redirects it there." Without a captive-portal redirect, a modern
 * phone OS's own connectivity check (an HTTP GET to a well-known probe URL
 * over DNS names this board's DHCP-assigned "no upstream router" AP can
 * never resolve to anything real) times out, the OS concludes "no internet"
 * and gives up on the network entirely -- exactly the observed loop. A real
 * DNS responder (any name resolves to this board's own AP IP) plus an HTTP
 * redirect for anything not already a known route turns that probe into a
 * hit, which is what makes every phone OS auto-pop its "sign in to network"
 * browser instead of dropping the connection.
 *
 * Bound to 0.0.0.0:53 rather than the AP interface specifically, and
 * started unconditionally alongside the netifs below (same "always-on,
 * negligible cost, no per-mode start/stop wiring needed" reasoning
 * start_ap_fallback_timer()'s own rescan_timer_cb() already uses for this
 * file): in STA-only operation nothing ever sends this board a DNS query
 * (it isn't anyone's configured resolver), so the task just blocks forever
 * on recvfrom() and costs nothing. It only ever answers queries that
 * actually arrive, which in practice only happens while the AP is up. */
static void dns_hijack_task(void *arg)
{
    (void)arg;

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(WIFI_PROV_TAG, "dns_hijack: socket() failed (errno %d) -- captive-portal redirect disabled", errno);
        startup_fault_note(STARTUP_FAULT_DNS_HIJACK);
        vTaskDeleteWithCaps(NULL);
        return;
    }

    struct sockaddr_in bind_addr = { 0 };
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    bind_addr.sin_port = htons(53);
    if (bind(sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) != 0) {
        ESP_LOGE(WIFI_PROV_TAG, "dns_hijack: bind(:53) failed (errno %d) -- captive-portal redirect disabled", errno);
        startup_fault_note(STARTUP_FAULT_DNS_HIJACK);
        close(sock);
        vTaskDeleteWithCaps(NULL);
        return;
    }

    /* Fixed at the softAP's well-known default (esp_netif_create_default_wifi_ap()
     * always assigns 192.168.4.1 and nothing in this file overrides it -- no
     * esp_netif_set_ip_info() call exists anywhere in wifi_prov.c) rather than
     * queried live from s_wifi.ap_netif, since this task starts before
     * esp_wifi_start() even runs and must not depend on AP-up ordering. */
    const uint32_t ap_ip = htonl(0xC0A80401u); /* 192.168.4.1 */

    uint8_t buf[512];
    while (true) {
        struct sockaddr_in from_addr;
        socklen_t from_len = sizeof(from_addr);
        int len = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&from_addr, &from_len);
        if (len < 12) {
            continue; /* shorter than a DNS header -- not a real query */
        }
        /* MED-1: responses, non-query opcodes, port-53 senders and anything
         * not from an AP-subnet station are dropped (see the helper). */
        if (from_addr.sin_family != AF_INET ||
            !wifi_prov_dns_query_acceptable(buf, len, from_addr.sin_addr.s_addr, ntohs(from_addr.sin_port))) {
            continue;
        }

        /* Only handles the single-question case every real stub resolver
         * sends (multi-question DNS queries are vanishingly rare and not
         * worth parsing for a hijack responder that only needs to satisfy
         * "does this name resolve to *something*"). QDCOUNT lives at bytes
         * 4-5; bail rather than build a wrong answer if it's not exactly 1. */
        uint16_t qdcount = ((uint16_t)buf[4] << 8) | buf[5];
        if (qdcount != 1) {
            continue;
        }

        /* Walk the QNAME (length-prefixed labels, terminated by a 0 byte) to
         * find where it ends, rather than assuming a fixed offset -- domain
         * names are variable length and this is the only way to find QTYPE/
         * QCLASS (4 bytes right after) or where to start appending the
         * answer record. */
        int qname_start = 12;
        int i = qname_start;
        while (i < len && buf[i] != 0) {
            i += buf[i] + 1;
            if (i >= len) break; /* malformed -- length ran off the packet */
        }
        if (i >= len || i + 5 > len) {
            continue; /* malformed query, nothing safe to reply to */
        }
        int qname_end = i + 1; /* one past the terminating 0 byte */
        int question_end = qname_end + 4; /* + QTYPE(2) + QCLASS(2) */

        /* Reply buffer: header + question (echoed verbatim) + one A answer
         * record. Answer uses name-compression pointer 0xC00C (back to the
         * question's QNAME at offset 12) instead of repeating the name. */
        uint8_t reply[512];
        if (question_end > (int)sizeof(reply) - 16) {
            continue; /* question too long to fit a reply in this buffer -- drop it */
        }
        memcpy(reply, buf, (size_t)question_end);

        reply[2] = 0x81; /* QR=1 (response), OPCODE=0, AA=1, TC=0, RD=echoed below */
        reply[3] = 0x80; /* RA=1, Z=0, RCODE=0 (no error) */
        reply[2] |= (buf[2] & 0x01); /* echo RD */
        reply[6] = 0x00; reply[7] = 0x01; /* ANCOUNT = 1 */
        reply[8] = 0x00; reply[9] = 0x00; /* NSCOUNT = 0 */
        reply[10] = 0x00; reply[11] = 0x00; /* ARCOUNT = 0 */

        int p = question_end;
        reply[p++] = 0xC0; reply[p++] = 0x0C; /* name = pointer to offset 12 */
        reply[p++] = 0x00; reply[p++] = 0x01; /* TYPE = A */
        reply[p++] = 0x00; reply[p++] = 0x01; /* CLASS = IN */
        reply[p++] = 0x00; reply[p++] = 0x00; reply[p++] = 0x00; reply[p++] = 0x3C; /* TTL = 60s */
        reply[p++] = 0x00; reply[p++] = 0x04; /* RDLENGTH = 4 */
        memcpy(&reply[p], &ap_ip, 4);
        p += 4;

        sendto(sock, reply, (size_t)p, 0, (struct sockaddr *)&from_addr, from_len);
    }
}

static TaskHandle_t s_dns_task_handle;

/* Raised 3072 -> 4096 2026-10-10: check_all_task_stack_budgets measured the static
 * walk at 2960 B, so 3072 B left -188 B once the 300 B overhead allowance counts.
 * PSRAM stack: 0 B DRAM impact. Single source for create + stack_margin_register. */
#define DNS_HIJACK_STACK_BYTES 4096

void start_dns_hijack_task(void)
{
    /* 2026-08-22: PSRAM stack. dns_hijack_task only does a UDP
     * recvfrom/sendto loop answering captive-portal DNS queries -- no
     * NVS/flash access, no direct SPI/I2C/UART hardware ownership. Unlike
     * wifi_prov's own owner_task (elsewhere in this split), this one never
     * calls esp_wifi_set_config()/nvs_save_*(). */
    BaseType_t created = xTaskCreatePinnedToCoreWithCaps(dns_hijack_task, "dns_hijack", DNS_HIJACK_STACK_BYTES, NULL, 4, &s_dns_task_handle,
                                                         tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (created != pdPASS) {
        ESP_LOGW(WIFI_PROV_TAG, "xTaskCreatePinnedToCoreWithCaps(dns_hijack) failed -- no captive-portal DNS redirect");
        startup_fault_note(STARTUP_FAULT_DNS_HIJACK);
        return;
    }
    stack_margin_register("dns_hijack", &s_dns_task_handle, DNS_HIJACK_STACK_BYTES);
}
