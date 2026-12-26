// Link-only stubs for test_dashboard_exec_http_handlers.c: the GET/status paths of
// dashboard_exec_http.c are in the same TU but are not exercised by the campaign-8
// matrix (start/stop/pause/resume/ack). Deliberately no headers: signatures are
// irrelevant for a symbol that is never called; calling one aborts the test loudly.
#include <stdio.h>
#include <stdlib.h>
#define STUB(n) long n(void) { fprintf(stderr, "UNEXPECTED CALL: " #n "\n"); abort(); return 0; }
STUB(safety_link_send_clear_trip)
STUB(profile_executor_get_status)
STUB(profile_executor_get_weak_release)
STUB(profiles_http_get)
STUB(run_state_get_boot_record)
STUB(run_state_boot_record_interrupted)
STUB(run_state_boot_interrupted_latched)
STUB(run_state_boot_interrupted_consume)
STUB(run_state_phase_name)
STUB(autotune_engine_allzones_active_unlocked) // pre-existing link break at b17b12c3f: dashboard_exec_http.c reads it for autotune_active, the handler is never called here
const char *DASH_TAG = "dash";
struct { char pad[256]; } s_dash;
