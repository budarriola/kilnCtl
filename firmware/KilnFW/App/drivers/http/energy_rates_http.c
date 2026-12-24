// energy_rates_http -- see the header. Thin: every rule is in persist/energy_rates.c.
#include "energy_rates_http.h"
#include "http_auth_http.h" // kiln_http_register()

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"

#include "backup_restore_state.h" /* backup_import_restore_in_flight() -- restore fence */
#include "cfg_fs_refusal_http.h"
#include "energy_rates.h"
#include "energy_rates_cfg.h"
#include "http_body_recv.h"
#include "persist_scratch.h"
#include "system_mode_gate_http.h" /* system_mode_gate_http_send_refusal() -- 409 */
#include "wifi_provision_http.h"

static const char *TAG = "energy_rates_http";

/* No large locals here (httpd task stack budget): the record, the body and the JSON live in PSRAM scratch. */
typedef struct {
    energy_rates_t rates;
    char text[ENERGY_RATES_JSON_MAX]; /* GET: the JSON; POST: the request body (ENERGY_RATES_BODY_MAX + 1 <= this) */
    char err[ENERGY_RATES_ERR_MAX];
} rates_scratch_t;

_Static_assert(ENERGY_RATES_BODY_MAX + 1u <= ENERGY_RATES_JSON_MAX, "one text buffer serves the body and the JSON");

static esp_err_t rates_get_handler(httpd_req_t *req)
{
    rates_scratch_t *sc = (rates_scratch_t *)persist_scratch_alloc(sizeof(*sc));
    if (sc == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return ESP_OK;
    }
    energy_rates_cfg_get(&sc->rates);
    size_t n = energy_rates_to_json(&sc->rates, sc->text, sizeof(sc->text));
    if (n == 0) {
        free(sc);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "rate schedule could not be formatted");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_send(req, sc->text, (ssize_t)n);
    free(sc);
    return err;
}

static esp_err_t rates_post_handler(httpd_req_t *req)
{
    if (cfg_fs_http_refuse_if_unmounted(req)) {
        return ESP_OK;
    }
    /* A restore's commit pass owns the stores; refuse a concurrent write (409), as POST /api/aux_outputs does. */
    if (backup_import_restore_in_flight()) {
        return system_mode_gate_http_send_refusal(
            req, "a backup restore or configuration change is in progress -- retry when it finishes");
    }
    if (req->content_len <= 0 || req->content_len > ENERGY_RATES_BODY_MAX) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body missing or too large (maximum 2048 bytes)");
        return ESP_OK;
    }
    rates_scratch_t *sc = (rates_scratch_t *)persist_scratch_alloc(sizeof(*sc));
    if (sc == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return ESP_OK;
    }
    if (!http_body_recv_full(req, sc->text, (size_t)req->content_len)) {
        free(sc);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body read failed");
        return ESP_OK;
    }
    sc->err[0] = '\0';
    if (!energy_rates_parse_form(sc->text, &sc->rates, sc->err, sizeof(sc->err))) {
        ESP_LOGW(TAG, "POST /api/rates refused: %s", sc->err);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, sc->err[0] ? sc->err : "invalid rate schedule");
        free(sc);
        return ESP_OK;
    }
    esp_err_t err = energy_rates_cfg_set(&sc->rates);
    free(sc);
    if (err != ESP_OK) {
        /* Nothing changed (live and stored schedules are as before): reported, not swallowed. */
        return cfg_fs_http_persist_failed_for(req, ENERGY_RATES_FILE_PATH, err);
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

esp_err_t energy_rates_http_start(void)
{
    /* Store first and unconditionally, as aux_outputs_http_start() does: only the routes depend on the server. */
    (void)energy_rates_cfg_start();
    httpd_handle_t server = wifi_provision_http_get_server();
    if (!server) {
        ESP_LOGE(TAG, "no HTTP server -- wifi_provision_http_start() must run first");
        return ESP_ERR_INVALID_STATE;
    }
    static const httpd_uri_t get_uri = {
        .uri = "/api/rates", .method = HTTP_GET, .handler = rates_get_handler,
    };
    static const httpd_uri_t post_uri = {
        .uri = "/api/rates", .method = HTTP_POST, .handler = rates_post_handler,
    };
    esp_err_t err = kiln_http_register(server, &get_uri);
    if (err == ESP_OK) {
        err = kiln_http_register(server, &post_uri);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "rate route registration failed: %s", esp_err_to_name(err));
    }
    return err;
}
