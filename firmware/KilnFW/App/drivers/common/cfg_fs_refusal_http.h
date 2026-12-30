#pragma once
/* Shared HTTP refusal for save routes now that cfg (LittleFS) is the only
 * persistence target. Header-only on purpose: no stack buffers, only string
 * literals, so it is safe on the httpd task's tight stack. */

#include <stdbool.h>
#include "cfg_fs.h"
#include "esp_err.h"
#include "esp_http_server.h"
#include "pref_cfg_fs.h"

/* Sends the 503 body for an unmounted cfg. Two literals, no buffer: the
 * recovery-mode variant (cfg_fs_skipped_for_recovery()) must not advise a
 * format, because the partition still holds the only saved config. */
static inline void cfg_fs_http_send_not_mounted(httpd_req_t *req)
{
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_set_type(req, "application/json");
    if (cfg_fs_skipped_for_recovery()) {
        httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"" CFG_FS_RECOVERY_SKIPPED_TEXT "\"}");
    } else {
        httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"" CFG_FS_NOT_MOUNTED_TEXT "\"}");
    }
}

/* Pre-check, call at the top of a save handler before any RAM mutation.
 * Returns true if the response was sent (503, body names the cause and the
 * remedy: format-confirm, or leaving recovery mode) and the handler must return ESP_OK. */
static inline bool cfg_fs_http_refuse_if_unmounted(httpd_req_t *req)
{
    if (cfg_fs_is_available()) {
        return false;
    }
    cfg_fs_http_send_not_mounted(req);
    return true;
}

/* Recovery text shared by every store_unreadable_at_boot 409 (persfx3 LOW-2). A reboot retries the read; if
 * the cause persists, GET /api/cfgfs names the store and these two routes clear it. */
#define CFG_FS_STORE_UNREADABLE_REASON "a stored setting could not be read at boot, so saves to it are refused to avoid overwriting it; reboot the controller to retry; if it persists after a reboot see GET /api/cfgfs (degraded), then clear it with a cfg format (POST /api/cfgfs/format_confirm?force_healthy=1, then reboot), which ERASES ALL cfg-stored settings: every user profile, the zones config and preferences; alternatively use a factory reset (scope kiln)"

/* PROFILESFX9 MED-1: the profile routes (save, delete, hidden.json) get their own text. Scope kiln erases only
 * kiln_nvs and the kiln cfg mirrors, never profiles_nvs, the profile files or hidden.json. A cfg format clears the
 * refusal only when the profile FILE is unreadable; an unreadable rev-floor blob in profiles_nvs survives it and is
 * cleared only by factory_reset scope=profiles (or all). */
#define CFG_FS_PROFILES_UNREADABLE_REASON \
    "a stored profile (or the hidden built-in list) could not be read at boot, so saves to it are refused to avoid overwriting it; reboot the " \
    "controller to retry; if it persists after a reboot see GET /api/cfgfs (degraded); factory_reset scope=profiles " \
    "(or scope=all) clears it and ERASES every user profile; a cfg format (POST /api/cfgfs/format_confirm?force_healthy=1, " \
    "then reboot) clears it only when the profile file itself is unreadable, and ERASES ALL cfg-stored settings: every " \
    "user profile, the zones config and preferences; a factory reset with scope kiln does not clear it"

/* FIRELOWFX3 LOW-1: the favorites store (prof_favusr in profiles_nvs) is cleared by NEITHER cfg format (erases the cfg
 * partition only) NOR factory reset scope kiln (does not touch profiles_nvs): only scope profiles erases it, and that
 * also erases every user profile. The generic text above would send the operator to remedies that cannot work. */
#define CFG_FS_FAVORITES_UNREADABLE_REASON     "the favorites list could not be read, so saves to it are refused to avoid overwriting it; this request " \
    "re-reads it each time, so retry (a reboot also retries); if it keeps failing, neither a cfg format nor a " \
    "factory reset with scope kiln clears it -- only factory_reset scope=profiles (or scope=all) does, and that ALSO " \
    "erases every user profile"

/* PROFILESFX4 LOW-A: prof_fav.bin itself is unreadable (rev-unknown). A cfg format erases the file, and factory reset
 * scope profiles/all deletes it (profiles_scope_cfg_files.c kRootPaths); scope kiln does NOT touch it. */
#define CFG_FS_FAVORITES_FILE_UNREADABLE_REASON \
    "the favorites file could not be read, so saves to it are refused to avoid overwriting it; reboot to "     "re-read it; if it keeps failing, factory_reset scope=profiles deletes it (and ERASES every user profile), or a "     "cfg format (POST /api/cfgfs/format_confirm?force_healthy=1) clears it (then reboot) but ERASES ALL cfg-stored settings: "     "every user profile, the zones config and preferences (scope=all does that too, and also wipes Wi-Fi and kiln NVS); factory reset scope kiln "     "does not clear it"

/* Post-failure response for a save that failed. 503 with the cfg text when the partition is unmounted; 409
 * store_unreadable_at_boot ONLY when the caller says THIS store is refused (`store_refused`) and the error is the
 * refusal's ESP_ERR_INVALID_STATE (persfx3 MED-2: a flash write error or OOM on another store is a 500, and a
 * different store being degraded must not rename it); else 500 naming a flash write failure. Never a fake
 * success. `adopted` < 0 omits the field. Returns ESP_OK so a handler can `return` it directly. */
#define CFG_FS_SEND_409_REASON(req, adopted, REASON)                                                              \
    do {                                                                                                          \
        if ((adopted) < 0) {                                                                                      \
            httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"store_unreadable_at_boot\",\"reason\":\"" REASON "\"}"); \
        } else if (adopted) {                                                                                     \
            httpd_resp_sendstr(req, "{\"ok\":false,\"adopted\":true,\"error\":\"store_unreadable_at_boot\",\"reason\":\"" REASON "\"}"); \
        } else {                                                                                                  \
            httpd_resp_sendstr(req, "{\"ok\":false,\"adopted\":false,\"error\":\"store_unreadable_at_boot\",\"reason\":\"" REASON "\"}"); \
        }                                                                                                         \
    } while (0)

/* `profiles` selects CFG_FS_PROFILES_UNREADABLE_REASON over the generic text for the 409. */
static inline esp_err_t cfg_fs_http_persist_failed_state_impl(httpd_req_t *req, bool store_refused, esp_err_t err,
                                                              int adopted, bool profiles)
{
    if (!cfg_fs_is_available()) {
        cfg_fs_http_send_not_mounted(req);
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    if (store_refused && err == ESP_ERR_INVALID_STATE) {
        httpd_resp_set_status(req, "409 Conflict");
        if (profiles) {
            CFG_FS_SEND_409_REASON(req, adopted, CFG_FS_PROFILES_UNREADABLE_REASON);
        } else {
            CFG_FS_SEND_409_REASON(req, adopted, CFG_FS_STORE_UNREADABLE_REASON);
        }
        return ESP_OK;
    }
    httpd_resp_set_status(req, "500 Internal Server Error");
    if (adopted < 0) {
        httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"could not be saved to flash\"}");
    } else if (adopted) {
        httpd_resp_sendstr(req, "{\"ok\":false,\"adopted\":true,\"error\":\"could not be saved to flash\"}");
    } else {
        httpd_resp_sendstr(req, "{\"ok\":false,\"adopted\":false,\"error\":\"could not be saved to flash\"}");
    }
    return ESP_OK;
}

static inline esp_err_t cfg_fs_http_persist_failed_state(httpd_req_t *req, bool store_refused, esp_err_t err,
                                                         int adopted)
{
    return cfg_fs_http_persist_failed_state_impl(req, store_refused, err, adopted, false);
}

/* PROFILESFX10 LOW-3: the single 409 body for "the stored zones config could not be read this boot" (moved here from
 * zones_http_post.c so every zones writer answers the same text). Names the actual recovery routes -- a reboot alone
 * retries the same unreadable file. String literal only, no buffer. */
static inline void cfg_fs_http_send_zones_undecided_409(httpd_req_t *req)
{
    httpd_resp_set_status(req, "409 Conflict");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req,
                       "{\"ok\":false,\"error\":\"zones_config_undecided\",\"reason\":\"the stored zones config "
                       "could not be read at boot, so a save would be lost or overwrite it; a reboot retries the read, "
                       "and if it stays unreadable use the recovery routes: factory reset with scope kiln, or a cfgfs "
                       "format (POST /api/cfgfs/format_confirm?force_healthy=1, then reboot), which ERASES ALL "
                       "cfg-stored settings: every user profile, the zones config and preferences\"}");
}

/* Profile routes: same, with the profile-specific 409 reason (PROFILESFX9 MED-1). */
static inline esp_err_t cfg_fs_http_persist_failed_state_profiles(httpd_req_t *req, bool store_refused, esp_err_t err,
                                                                  int adopted)
{
    return cfg_fs_http_persist_failed_state_impl(req, store_refused, err, adopted, true);
}

static inline esp_err_t cfg_fs_http_persist_failed_profiles_for(httpd_req_t *req, const char *store, esp_err_t err)
{
    return cfg_fs_http_persist_failed_state_profiles(req, cfg_fs_degraded_is(store), err, -1);
}

/* Per-store form: `store` is the cfg path the handler's own store registers in the degraded table
 * (e.g. "zones.json", UNIT_PREF_FILE_PATH). */
static inline esp_err_t cfg_fs_http_persist_failed_for(httpd_req_t *req, const char *store, esp_err_t err)
{
    return cfg_fs_http_persist_failed_state(req, cfg_fs_degraded_is(store), err, -1);
}

/* Favorites-only form: same as cfg_fs_http_persist_failed_for(), but the 409 carries the favorites-specific reason. */
static inline esp_err_t cfg_fs_http_persist_failed_favorites(httpd_req_t *req, const char *store, esp_err_t err)
{
    /* PROFILESFX4 LOW-A: the cfg FILE itself unreadable (rev-unknown) has its own text: cfg format and scope
     * profiles/all clear it, scope kiln does not. */
    if (cfg_fs_is_available() && cfg_fs_degraded_is(store) && err == ESP_ERR_INVALID_STATE) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_status(req, "409 Conflict");
        if (pref_cfg_fs_rev_unknown(store)) {
            httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"store_unreadable_at_boot\",\"reason\":\"" CFG_FS_FAVORITES_FILE_UNREADABLE_REASON "\"}");
        } else {
            httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"store_unreadable_at_boot\",\"reason\":\"" CFG_FS_FAVORITES_UNREADABLE_REASON "\"}");
        }
        return ESP_OK;
    }
    return cfg_fs_http_persist_failed_for(req, store, err);
}

/* The electricity-rate store (energy_rates.dat) gets its own 409 text (rates only, never a cfg format): a rejected file is
 * cleared by POST /api/cfgfs/discard_rejected?store=energy_rates.dat (the rates page offers it), a boot-time read that
 * ran out of memory only by a restart. */
#define CFG_FS_ENERGY_RATES_UNREADABLE_REASON \
    "the saved rate schedule could not be read at boot, so saving is refused to avoid overwriting it; if the file was " \
    "rejected, an admin can discard it (the saved schedule is deleted, a copy of the damaged file is kept) and then save again; " \
    "otherwise restart the controller when no firing is running"
static inline esp_err_t cfg_fs_http_persist_failed_rates(httpd_req_t *req, const char *store, esp_err_t err)
{
    if (cfg_fs_is_available() && cfg_fs_degraded_is(store) && err == ESP_ERR_INVALID_STATE) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_status(req, "409 Conflict");
        CFG_FS_SEND_409_REASON(req, -1, CFG_FS_ENERGY_RATES_UNREADABLE_REASON);
        return ESP_OK;
    }
    return cfg_fs_http_persist_failed_for(req, store, err);
}

/* Handlers with no store/error to name: unmounted -> 503, otherwise 500. Never the unreadable-store 409. */
static inline esp_err_t cfg_fs_http_persist_failed(httpd_req_t *req)
{
    return cfg_fs_http_persist_failed_state(req, false, ESP_FAIL, -1);
}

/* Same as cfg_fs_http_persist_failed_for(), for a writer that can report whether the new value was
 * nonetheless ADOPTED into RAM (file read back with it, live state matches) even though the save as a whole
 * failed. Mounted case adds "adopted":true|false; the unmounted 503 is unchanged. */
static inline esp_err_t cfg_fs_http_persist_failed_adopted_for(httpd_req_t *req, bool adopted, const char *store,
                                                               esp_err_t err)
{
    return cfg_fs_http_persist_failed_state(req, cfg_fs_degraded_is(store), err, adopted ? 1 : 0);
}

static inline esp_err_t cfg_fs_http_persist_failed_adopted(httpd_req_t *req, bool adopted)
{
    return cfg_fs_http_persist_failed_state(req, false, ESP_FAIL, adopted ? 1 : 0);
}
