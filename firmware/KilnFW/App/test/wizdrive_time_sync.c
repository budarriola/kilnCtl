/* wizdrive_time_sync.c -- the real time_sync.c for the loopback host front, with two seams:
 *  - the SNTP callback the module registers is captured, so the host can say "the clock just synced" (wiz_sync_clock())
 *  - time(NULL) carries an offset the host can move (wiz_time_advance()), so a TOTP step passes without waiting
 * Nothing else of time_sync.c is changed. */
#include <time.h>
#include "esp_netif_sntp.h"
esp_err_t wiz_sntp_init(const esp_sntp_config_t *config);
#define esp_netif_sntp_init wiz_sntp_init
long long wiz_time_offset_s(void);
static time_t wiz_time(time_t *out) { time_t t = time(NULL) + (time_t)wiz_time_offset_s(); if (out) *out = t; return t; }
#define time wiz_time
#include "../drivers/net/time_sync.c"
#undef time
#undef esp_netif_sntp_init
static sntp_sync_time_cb_t s_wiz_cb;
static long long s_wiz_off;
esp_err_t wiz_sntp_init(const esp_sntp_config_t *config) { s_wiz_cb = config ? config->sync_cb : NULL; return ESP_OK; }
long long wiz_time_offset_s(void) { return s_wiz_off; }
void wiz_time_advance(long long s) { s_wiz_off += s; }
void wiz_sync_clock(void) { struct timeval tv = { (long)time(NULL) + (long)s_wiz_off, 0 }; if (s_wiz_cb) s_wiz_cb(&tv); }
