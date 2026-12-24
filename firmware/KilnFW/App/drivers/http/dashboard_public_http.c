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
 *   thermo_count       how many zones exist
 *   relay_names[]      the four relay labels
 *   aux_relays[]       relay numbers (1-based) that are enabled aux outputs: shown read-only, state from /api/status
 *   kiln_config_name   the active kiln configuration's name, or null
 *   autotune_active    an autotune run is in progress (the dashboard shows one notice line; details need login)
 * NOT in it, by design: any limit, guard or safety threshold, PID or model value, calibration or current
 * baseline, credential, network or Wi-Fi detail, backup data, update or recovery state. The host test pins that
 * by key.
 *
 * Memory: the document is built in a PSRAM-first scratch buffer (persist_scratch_alloc), never in a stack
 * local: this runs on the httpd task whose stack is nearly full on its worst path. */

#include "persist_scratch.h" // persist_scratch_alloc(): PSRAM-first scratch
#include "dashboard_http_internal.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "autotune_engine.h"
#include "aux_outputs_cfg.h"
#include "dashboard_json.h"
#include "kiln_cfg_store.h"
#include "zones_config_accessors.h"

/* 3 zones * (~120 B) + 4 names * 34 B + kiln name 50 B + fixed text: well under 1 KiB. */
#define DASH_PUBLIC_JSON_CAP 1536u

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
        APPEND("%s{\"zone\":%u,\"name\":\"%s\",\"zone_type\":%u,\"thermo_mask\":%u,\"relay_mask\":%u,\"ct_mask\":%u}",
               i == 0 ? "" : ",", (unsigned)i, name_escaped, (unsigned)type, (unsigned)thermo, (unsigned)relay,
               (unsigned)ct);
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
    APPEND(",\"autotune_active\":%s}", autotune_engine_is_active() ? "true" : "false");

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
