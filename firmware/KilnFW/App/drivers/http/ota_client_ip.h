#ifndef OTA_CLIENT_IP_H
#define OTA_CLIENT_IP_H
/* The client-address helpers defined in ota_http.c, in a header of their own so the login, session and auth routes
 * include the real prototype instead of declaring it by hand (ota_http_internal.h is for the OTA split files only). */
#include <stdbool.h>
#include <stddef.h>

#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Client IP formatting (used for logging by every mutating handler in the esp/pico/recovery files, and by
 * ota_http.c/http_auth_http.c/web_auth_session_status_http.c elsewhere). */
void ota_http_get_client_ip(httpd_req_t *req, char *out, size_t out_len);

/* Checked variant: same lookup, but returns true only when a real client address was genuinely determined, false when
 * `out` holds the shared "unknown" sentinel. A caller that STORES/binds a new session to `out` must check this
 * return value (see web_auth_login_http.c's login_post_handler()). */
bool ota_http_get_client_ip_checked(httpd_req_t *req, char *out, size_t out_len);

#ifdef __cplusplus
}
#endif

#endif
