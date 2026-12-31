/* GET /api/dashboard_public -- the read-only display subset the dashboard needs while nobody is logged in
 * (owner decision 2026-12-24: everything useful for monitoring the kiln is shown logged out; changing anything
 * stays behind login). ROUTE_TIER_OPEN, like /api/status and /api/profile_exec that the dashboard already reads
 * the live values from.
 *
 * Why a new body and not a lower tier for the admin ones: /api/zones carries every setting (guard limits, gains,
 * model, calibration), /api/aux_outputs the aux control settings, /api/kiln_configs and /api/profiles the whole
 * saved-config library. This body carries only what the dashboard DRAWS:
 *   zones[]            zone (index), name, zone_type (0 heater, 1 on/off), thermo_mask, relay_mask, ct_mask
 *                      (which thermocouple, relay and current sensor belong to the zone: the names on the cards,
 *                      the relay chips and the current readings). Only the zones that exist (thermo_count).
 *                      low_fit_c (only on a zone the start popup's low-level warning judges): the temperature its
 *                      heating settings were measured at, for a login that cannot read /api/zones_diag.
 *                      cal_over_c (only on a zone whose calibration offset is over 25 C): that offset's absolute value, for the start popup's warning.
 *   thermo_count       how many zones exist
 *   relay_names[]      the four relay labels
 *   aux_relays[]       relay numbers (1-based) that are enabled aux outputs: shown read-only, state from /api/status
 *   kiln_config_name   the active kiln configuration's name, or null
 *   ct_off_cal         (only when true) the safety processor says current sensors are not installed although a zone has a stored normal current
 *                      (one plain line on the dashboard; no value, no zone, no setting is given)
 *   autotune_active    an autotune run is in progress (the dashboard shows one notice line; details need login)
 *   elements           (AGEFW-2; only when the element ageing measurement has something to say) {state, zone, zones, percent, counted, needed, stage, last_use}: the plain
 *                      result of persist/element_watch (monitoring information; the sentences are the page's). Read only.
 * NOT in it, by design: any limit, guard or safety threshold, PID or model value, calibration or current
 * baseline, credential, network or Wi-Fi detail, backup data, update or recovery state. The host test pins that
 * by key.
 *
 * Memory: the document is built in a PSRAM-first scratch buffer (persist_scratch_alloc), never in a stack
 * local: this runs on the httpd task whose stack is nearly full on its worst path. */

#include "persist_scratch.h" // persist_scratch_alloc(): PSRAM-first scratch
#include "dashboard_http_internal.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "autotune_engine.h"
#include "aux_outputs_cfg.h"
#include "cal_offset_warn.h"
#include "dashboard_json.h"
#include "element_watch_state.h"
#include "element_watch_text.h"
#include "kiln_cfg_store.h"
#include "safety_cfg_store.h"
#include "zones_config_accessors.h"

/* L5 (NOTICES): the one fact the start popup's low-level warning needs for a login that cannot read /api/zones_diag (admin only): the temperature the zone's
 * heating settings were measured at, written ONLY for a zone the warning judges (heater with a relay in PID or PID-fuzzy mode, a complete stored model, a known
 * fit temperature, no stored loss curve; the same rule as main_page.html slowKilnZones + computeLowLevelWarn). Not a gain, not a model value, no other diagnostics. */
static bool low_fit_temp_c(uint8_t zi, zone_type_t type, uint8_t relay, float *out_c)
{
    zone_control_mode_t mode = ZONE_CONTROL_MODE_OFF;
    float k = 0.0f, tau = 0.0f, dead = 0.0f, fit = 0.0f, amb = 0.0f, a = 0.0f, b = 0.0f, ta = 0.0f, tl = 0.0f, th = 0.0f;
    uint8_t src = 0;
    if (type != ZONE_TYPE_HEATER || relay == 0) return false;
    if (!zones_config_get_control_mode(zi, &mode) || (mode != ZONE_CONTROL_MODE_PID && mode != ZONE_CONTROL_MODE_PID_FUZZY)) return false;
    if (!zones_config_get_model(zi, &k, &tau, &dead) || !(k > 0.0f && tau > 0.0f && dead > 0.0f)) return false;
    if (!zones_config_get_model_fit_context(zi, &fit, &amb) || !(fit > -200.0f && fit < 3000.0f)) return false;
    if (!zones_config_get_loss_model(zi, &src, &a, &b, &ta, &tl, &th) || src != 0u) return false;
    *out_c = fit;
    return true;
}

/* L6 (NOTICES): current sensors are switched off in the setup (the safety processor parameter ct_installed, id 0x0109, set to 0; unset reads as installed) although at least one zone was
 * calibrated with one (a stored normal current). Only the yes/no leaves this function. */
static bool ct_off_but_calibrated(uint8_t zone_count)
{
    bool off = false;
    const size_t n = safety_cfg_store_param_count();
    for (size_t i = 0; i < n && !off; i++) {
        safety_cfg_param_t row;
        memset(&row, 0, sizeof(row));
        if (safety_cfg_store_get_by_index(i, &row) && row.set && row.param_id == 0x0109u && row.value.u8_val == 0u) off = true;
    }
    if (!off) return false;
    for (uint8_t z = 0; z < zone_count; z++) {
        float amps = 0.0f;
        bool measured = false;
        if (zones_config_get_normal_current(z, &amps, &measured) && measured && amps > 0.0f) return true;
    }
    return false;
}

/* 3 zones * (~140 B) + 4 names * 34 B + kiln name 50 B + fixed text: well under 1 KiB. */
#define DASH_PUBLIC_JSON_CAP 1792u /* + the elements object (at most EW_TEXT_JSON_MAX + 12) */

esp_err_t dashboard_public_get_handler(httpd_req_t *req)
{
    char *json = persist_scratch_alloc(DASH_PUBLIC_JSON_CAP);
    if (json == NULL) {
        ESP_LOGE(DASH_TAG, "GET /api/dashboard_public: malloc(%u) failed", (unsigned)DASH_PUBLIC_JSON_CAP);
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"out of memory building the response\"}");
    }
    const size_t cap = DASH_PUBLIC_JSON_CAP;
    size_t o = 0;
    int w;

#define APPEND(...)                                                  \
    do {                                                              \
        w = snprintf(json + o, cap - o, __VA_ARGS__);                 \
        if (w < 0 || (size_t)w >= cap - o) goto overflow;             \
        o += (size_t)w;                                               \
    } while (0)

    uint8_t zone_count = zones_config_get_thermo_count();
    if (zone_count > MAX31856_CHANNEL_COUNT) zone_count = MAX31856_CHANNEL_COUNT;
    APPEND("{\"thermo_count\":%u,\"zones\":[", (unsigned)zone_count);
    for (uint8_t i = 0; i < zone_count; i++) {
        char name[ZONE_NAME_MAX_LEN + 1] = {0};
        char name_escaped[ZONE_NAME_MAX_LEN * 2 + 1];
        uint8_t thermo = 0, relay = 0, ct = 0;
        zone_type_t type = ZONE_TYPE_HEATER;
        (void)zones_config_get_name(i, name, sizeof(name));
        (void)zones_config_get_thermo_mask(i, &thermo);
        (void)zones_config_get_relay_mask(i, &relay);
        (void)zones_config_get_ct_mask(i, &ct);
        (void)zones_config_get_zone_type(i, &type);
        json_escape(name, name_escaped, sizeof(name_escaped));
        float low_fit = 0.0f;
        const bool has_low_fit = low_fit_temp_c(i, type, relay, &low_fit);
        APPEND("%s{\"zone\":%u,\"name\":\"%s\",\"zone_type\":%u,\"thermo_mask\":%u,\"relay_mask\":%u,\"ct_mask\":%u",
               i == 0 ? "" : ",", (unsigned)i, name_escaped, (unsigned)type, (unsigned)thermo, (unsigned)relay,
               (unsigned)ct);
        if (has_low_fit) APPEND(",\"low_fit_c\":%.1f", (double)low_fit);
        /* OFFSETWARN: only when the zone's calibration offset is over 25 C (the start popup warns a login that cannot read /api/zones): its absolute value, nothing else about the setting. */
        float cal = 0.0f;
        if (thermo != 0u && thermo != 8u && zones_config_get_cal_offset(i, &cal) && cal_offset_is_large(cal)) APPEND(",\"cal_over_c\":%.1f", (double)fabsf(cal));
        APPEND("}");
    }
    APPEND("],\"relay_names\":[");
    for (uint8_t r = 1; r <= AUX_OUTPUTS_COUNT; r++) {
        char rn[RELAY_NAME_MAX_LEN + 1] = {0};
        char rn_escaped[RELAY_NAME_MAX_LEN * 2 + 1];
        (void)zones_config_get_relay_name(r, rn, sizeof(rn));
        json_escape(rn, rn_escaped, sizeof(rn_escaped));
        APPEND("%s\"%s\"", r == 1 ? "" : ",", rn_escaped);
    }
    APPEND("],\"aux_relays\":[");
    {
        bool first = true;
        for (uint8_t r = 1; r <= AUX_OUTPUTS_COUNT; r++) {
            aux_output_t a;
            if (!aux_outputs_cfg_get(r, &a) || !a.enabled || a.conflicted) continue;
            APPEND("%s%u", first ? "" : ",", (unsigned)r);
            first = false;
        }
    }
    {
        char kname[KILN_CFG_NAME_MAX_LEN + 1] = {0};
        char kname_escaped[KILN_CFG_NAME_MAX_LEN * 2 + 1];
        int32_t active = kiln_cfg_store_get_active_id();
        if (active != KILN_CFG_NO_ACTIVE_ID && kiln_cfg_store_get_name(active, kname, sizeof(kname))) {
            json_escape(kname, kname_escaped, sizeof(kname_escaped));
            APPEND("],\"kiln_config_name\":\"%s\"", kname_escaped);
        } else {
            APPEND("],\"kiln_config_name\":null");
        }
    }
    if (ct_off_but_calibrated(zone_count)) APPEND(",\"ct_off_cal\":true");
    APPEND(",\"autotune_active\":%s", autotune_engine_is_active() ? "true" : "false");
    {
        /* AGEFW-2: the element ageing result, for every role (monitoring information). No key while there is nothing to say (no sensors, no record). */
        ew_out_t ew;
        static const char key[] = ",\"elements\":";
        if (element_watch_get(&ew) && cap - o > sizeof(key) + EW_TEXT_JSON_MAX) {
            /* written straight into the response buffer: no second buffer on the httpd task's stack */
            const size_t n = element_watch_text_json(&ew, json + o + sizeof(key) - 1u, cap - o - (sizeof(key) - 1u));
            if (n > 0u) {
                memcpy(json + o, key, sizeof(key) - 1u);
                o += sizeof(key) - 1u + n;
            }
        }
    }
    APPEND("}");

    httpd_resp_set_type(req, "application/json");
    {
        esp_err_t sent = httpd_resp_send(req, json, (ssize_t)o);
        free(json);
        return sent;
    }

overflow:
    ESP_LOGE(DASH_TAG, "GET /api/dashboard_public JSON overflowed %u bytes at o=%u", (unsigned)cap, (unsigned)o);
    free(json);
    httpd_resp_set_status(req, "500 Internal Server Error");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"dashboard body too large to encode\"}");
#undef APPEND
}
