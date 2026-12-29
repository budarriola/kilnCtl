/* POST /api/elements/restart -- "Measure again" on the dashboard's Elements card (AGEFW-2). The kiln forgets how strong the elements were and measures
 * them again over the next three firings: element_watch_restart() posts the request, the measurement's owner (the telemetry task) takes it on its next tick.
 * ADMIN tier (route_tier_table.h): it throws away a stored measurement, so it needs a login. Politely refused while a firing or an autotune run is under
 * way (409, one plain sentence): the measurement belongs to whole firings, and a restart in the middle of one would count a part of it.
 * No body is read. The read side of the result is the "elements" object of GET /api/dashboard_public (dashboard_public_http.c).
 * HARD RULE as element_watch.h: nothing in control reads the measurement. */
#include "dashboard_http_internal.h"

#include "autotune_engine.h"
#include "element_watch_state.h"
#include "profile_executor.h"

esp_err_t elements_restart_post_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/json");
    if (profile_executor_state_is_running_or_paused() || autotune_engine_is_active() || autotune_engine_allzones_active()) {
        httpd_resp_set_status(req, "409 Conflict");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"A firing or an autotune run is under way. Measure again when it has finished.\"}");
    }
    element_watch_restart();
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}
