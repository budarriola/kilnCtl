// Host test (AGEFW-2): POST /api/elements/restart ("Measure again") from the REAL dashboard_elements_http.c. The executor, the autotune engine, the
// measurement's restart request and the httpd transport are fakes. Tier (ADMIN) is pinned by route_tier_table.h and check_route_tier_coverage.ps1.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_test_failures = 0;
int g_test_count = 0;

#include "test_common.h"

#include "../drivers/http/dashboard_elements_http.c"

static bool f_exec_busy, f_at_active, f_az_active;
static int f_restarts;
bool profile_executor_state_is_running_or_paused(void) { return f_exec_busy; }
bool autotune_engine_is_active(void) { return f_at_active; }
bool autotune_engine_allzones_active(void) { return f_az_active; }
void element_watch_restart(void) { f_restarts++; }

static int s_status;
static char s_type[32];
static char s_reply[512];
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) { (void)r; s_status = atoi(s); return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { (void)r; snprintf(s_type, sizeof(s_type), "%s", t); return ESP_OK; }
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s) { (void)r; snprintf(s_reply, sizeof(s_reply), "%s", s); return ESP_OK; }

static void post(void)
{
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    s_status = 200; s_reply[0] = 0; s_type[0] = 0;
    (void)elements_restart_post_handler(&req);
}

int main(void)
{
    TEST_SECTION("POST /api/elements/restart");
    post();
    TEST_CHECK(s_status == 200 && f_restarts == 1 && strcmp(s_reply, "{\"ok\":true}") == 0 && strcmp(s_type, "application/json") == 0, "idle kiln: the request is posted once and answered ok");
    f_exec_busy = true; post();
    TEST_CHECK(s_status == 409 && f_restarts == 1 && strstr(s_reply, "\"ok\":false") && strstr(s_reply, "firing or an autotune run is under way"), "a firing running or paused: politely refused, nothing posted");
    f_exec_busy = false; f_at_active = true; post();
    TEST_CHECK(s_status == 409 && f_restarts == 1, "a step or relay autotune: refused");
    f_at_active = false; f_az_active = true; post();
    TEST_CHECK(s_status == 409 && f_restarts == 1, "the all-zones autotune: refused");
    f_az_active = false; post();
    TEST_CHECK(s_status == 200 && f_restarts == 2, "and accepted again when everything is idle");
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures ? 1 : 0;
}
