// update_http_internal.h -- the few update_http.c internals the GitHub fetch path (update_fetch.c)
// reuses so it applies the same refusals as the manual stage upload.
#ifndef KILNCTL_UPDATE_HTTP_INTERNAL_H
#define KILNCTL_UPDATE_HTTP_INTERNAL_H

#include <stdbool.h>

#include "esp_http_server.h"
#include "update_policy.h"
#include "update_stage.h"

#ifdef __cplusplus
extern "C" {
#endif

// The single stager instance (valid once update_http_start() has run).
update_stage_t *update_http_stage(void);

// The mode gate alone (409 while a firing or autotune runs), for a route that must not claim the
// update slot (the release check). Returns true (response already sent) when refused.
bool update_http_mode_gate_refuses(httpd_req_t *req, const char *what, const char *ip);

// Mode gate, then OTA interlock, then the update claim, in the manual upload's order. Returns true
// (response already sent) when refused. On false the claim is HELD: the caller releases it with
// ota_http_update_end().
bool update_http_gate_refuses(httpd_req_t *req, const char *what, const char *ip);

// The running image's identity for the policy (update_fetch.c's running_identity()); cand_commit
// is the candidate's commit, used to expand the build's short commit id. NULL/"" = unknown.
// True once a GitHub-fetch flash-writer op timed out: stage upload/clear may stay BUSY until reboot.
bool update_fetch_writer_wedged(void);

// M6: the install-time policy re-check (update_install_http.c): the policy gate re-run against the staged image
// with the overrides carried by the install request. false = refused, msg holds the reason.
typedef struct {
    bool force;
    bool allow_downgrade;
    const char *confirm; // typed confirm text, may be NULL
} update_install_flags_t;
bool update_http_install_recheck(const update_install_flags_t *flags, char *msg, size_t cap);

void update_fetch_running_identity(update_identity_t *r, const char *cand_commit);

#ifdef __cplusplus
}
#endif

#endif // KILNCTL_UPDATE_HTTP_INTERNAL_H
