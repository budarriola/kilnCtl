// run_energy_http -- see the header. Thin: the accounting is persist/run_energy.c.
#include "run_energy_http.h"
#include "http_auth_http.h" // kiln_http_register()

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"

#include "persist_scratch.h"
#include "wifi_provision_http.h"

static const char *TAG = "run_energy_http";

/* The httpd task has little stack: the snapshot copy scratch, the snapshot and the JSON live in one PSRAM block. */
typedef struct {
    uint32_t bucket_scratch[RUN_ENERGY_BUCKETS];
    run_energy_snapshot_t snap;
    char json[RUN_ENERGY_HTTP_JSON_MAX];
} re_http_scratch_t;

static const char *flag_text(bool b)
{
    return b ? "true" : "false";
}

size_t run_energy_http_format(const run_energy_snapshot_t *s, char *out, size_t cap)
{
    if (s == NULL || out == NULL || cap == 0u) {
        return 0u;
    }
    const bool valid = s->valid != 0u;
    const char *state = !valid ? "none" : (s->active ? "running" : "ended");
    const uint32_t f = s->flags;
    /* source: "none" with no run; "estimated" when no second was measured; "measured" when the estimate covered at most 5 percent of the
     * accounted seconds and the plausibility net never switched (measured_low clear); otherwise "mixed". */
    const char *source = "mixed";
    if (!valid) {
        source = "none";
    } else if (s->measured_s == 0u) {
        source = "estimated";
    } else if ((uint64_t)s->estimated_s * 20u <= (uint64_t)s->measured_s + (uint64_t)s->estimated_s &&
               (f & RUN_ENERGY_FLAG_MEASURED_LOW) == 0u) {
        source = "measured";
    }
    /* Buckets in use: the ones the elapsed time reaches, and never fewer than the last non-zero one. */
    uint32_t n = 0u;
    if (valid) {
        uint64_t want = ((uint64_t)s->elapsed_s + (RUN_ENERGY_BUCKET_S - 1u)) / RUN_ENERGY_BUCKET_S;
        n = want > RUN_ENERGY_BUCKETS ? RUN_ENERGY_BUCKETS : (uint32_t)want;
        for (uint32_t i = RUN_ENERGY_BUCKETS; i > n; i--) {
            if (s->buckets[i - 1u] != 0u) {
                n = i;
                break;
            }
        }
    }
    int w = snprintf(out, cap,
                     "{\"v\":1,\"state\":\"%s\",\"source\":\"%s\",\"flags\":%u,"
                     "\"measured_low\":%s,\"measured_high\":%s,\"measured_below_nameplate\":%s,\"measured_untrusted\":%s,\"nameplate_missing\":%s,"
                     "\"rebased\":%s,\"overflow_48h\":%s,\"bucket_saturated\":%s,"
                     "\"bucket_s\":%u,\"elapsed_s\":%lu,\"ended_ago_s\":%lu,\"total_wh\":%lu,\"overflow_wh\":%lu,"
                     "\"measured_s\":%lu,\"estimated_s\":%lu,\"buckets\":[",
                     state, source, (unsigned)f, flag_text((f & RUN_ENERGY_FLAG_MEASURED_LOW) != 0u),
                     flag_text((f & RUN_ENERGY_FLAG_MEASURED_HIGH) != 0u), flag_text((f & RUN_ENERGY_FLAG_MEASURED_BELOW_NAMEPLATE) != 0u),
                     flag_text((f & RUN_ENERGY_FLAG_MEASURED_UNTRUSTED) != 0u),
                     flag_text((f & RUN_ENERGY_FLAG_NAMEPLATE_MISSING) != 0u), flag_text((f & RUN_ENERGY_FLAG_REBASED) != 0u),
                     flag_text((f & RUN_ENERGY_FLAG_OVERFLOW_48H) != 0u), flag_text((f & RUN_ENERGY_FLAG_BUCKET_SATURATED) != 0u),
                     (unsigned)RUN_ENERGY_BUCKET_S, (unsigned long)s->elapsed_s, (unsigned long)(s->active ? 0u : s->ended_ago_s),
                     (unsigned long)s->total_wh, (unsigned long)s->overflow_wh, (unsigned long)s->measured_s,
                     (unsigned long)s->estimated_s);
    if (w < 0 || (size_t)w >= cap) {
        return 0u;
    }
    size_t o = (size_t)w;
    for (uint32_t i = 0; i < n; i++) {
        w = snprintf(out + o, cap - o, "%s%u", i ? "," : "", (unsigned)s->buckets[i]);
        if (w < 0 || (size_t)w >= cap - o) {
            return 0u;
        }
        o += (size_t)w;
    }
    if (o + 3u > cap) { /* "]}" and the NUL */
        return 0u;
    }
    out[o++] = ']';
    out[o++] = '}';
    out[o] = '\0';
    return o;
}

static esp_err_t run_energy_get_handler(httpd_req_t *req)
{
    re_http_scratch_t *sc = (re_http_scratch_t *)persist_scratch_alloc(sizeof(*sc));
    if (sc == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return ESP_OK;
    }
    /* The snapshot takes and releases the run_energy critical section inside; nothing is held across the send. */
    (void)run_energy_get_snapshot(&sc->snap, sc->bucket_scratch);
    size_t n = run_energy_http_format(&sc->snap, sc->json, sizeof(sc->json));
    if (n == 0u) {
        free(sc);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "run energy could not be formatted");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_send(req, sc->json, (ssize_t)n);
    free(sc);
    return err;
}

esp_err_t run_energy_http_start(void)
{
    httpd_handle_t server = wifi_provision_http_get_server();
    if (!server) {
        ESP_LOGE(TAG, "no HTTP server -- wifi_provision_http_start() must run first");
        return ESP_ERR_INVALID_STATE;
    }
    static const httpd_uri_t get_uri = {
        .uri = "/api/run_energy", .method = HTTP_GET, .handler = run_energy_get_handler,
    };
    esp_err_t err = kiln_http_register(server, &get_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "run_energy route registration failed: %s", esp_err_to_name(err));
    }
    return err;
}
