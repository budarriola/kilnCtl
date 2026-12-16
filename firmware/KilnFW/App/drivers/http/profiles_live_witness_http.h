// profiles_live_witness_http -- POST /api/profile/live/witness (docs/WITNESS_CONE_PLAN.md sec 5.2, WP9): the one ADMIN route for the witness-cone
// actions setup, preview, apply, learn_undo and reset_learned. Every profile change goes through the live-edit core (live_edit_apply.c); every
// number comes from the pure cores (witness_cone/trim/hotstart/learn/tc) and the executor's witness record. JSON is degrees C with temp_unit for
// the front end, no sentences and no unit text.
#ifndef PROFILES_LIVE_WITNESS_HTTP_H
#define PROFILES_LIVE_WITNESS_HTTP_H

#include "esp_err.h"
#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Creates the route lock and registers the route on `server` (profiles_live_http_start() calls it with the live-edit routes). */
esp_err_t profiles_live_witness_http_register(httpd_handle_t server);

#ifdef __cplusplus
}
#endif

#endif /* PROFILES_LIVE_WITNESS_HTTP_H */
