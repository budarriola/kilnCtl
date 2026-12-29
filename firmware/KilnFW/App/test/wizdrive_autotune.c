/* wizdrive_autotune.c -- the real all-zones autotune START handler (dashboard_autotune_http.c) for the loopback host front, over the
 * REAL tuned-set rule (autotune_engine_allzones.c up to AZ_TUNED_SET_ONLY: which zone may be tuned, and the refusal text when none).
 * NOT real: the rest of the engine. autotune_engine_run_all_opt below is a stand-in that applies the real tuned set, refuses an
 * empty one with the engine's own text, and otherwise says "started" without any heat or checks (no readings, limits, estimate). */
#define KILNCTL_PERSIST_SCRATCH_TEST_HOOK 1
#define __attribute__(x)
#define AZ_TUNED_SET_ONLY 1
#include "../drivers/control/autotune_engine_allzones.c"
#include "../drivers/http/dashboard_autotune_http.c"

static unsigned s_az_mask;
unsigned wiz_autotune_started_mask(void) { return s_az_mask; }
bool autotune_engine_run_all_opt(float t_test_c, bool long_warmup, char *err_msg, size_t err_cap)
{
    (void)t_test_c; (void)long_warmup;
    autotune_az_set_t set;
    autotune_az_tuned_set(&set);
    if (set.tuned_mask == 0u) { az_refuse_no_zone(&set, err_msg, err_cap); return false; }
    s_az_mask = set.tuned_mask;
    return true;
}
bool autotune_engine_run_all(float t_test_c, char *err_msg, size_t err_cap) { return autotune_engine_run_all_opt(t_test_c, false, err_msg, err_cap); }

/* handlers of the same file that the drive never calls: refuse or report nothing */
bool autotune_engine_run(uint8_t z, float d, autotune_rule_t r, char *e, size_t c) { (void)z; (void)d; (void)r; if (e && c) snprintf(e, c, "not available in the host drive"); return false; }
bool autotune_engine_run_relay(uint8_t z, float sp, float rd, float h, autotune_rule_t r, char *e, size_t c) { (void)z; (void)sp; (void)rd; (void)h; (void)r; if (e && c) snprintf(e, c, "not available in the host drive"); return false; }
bool autotune_engine_accept(const autotune_accept_opts_t *o, autotune_accept_result_t *out) { (void)o; (void)out; return false; }
void autotune_engine_get_status(autotune_engine_status_t *out) { memset(out, 0, sizeof(*out)); }
size_t autotune_engine_get_trace(autotune_sample_t *o, size_t s0, size_t m) { (void)o; (void)s0; (void)m; return 0; }
uint32_t autotune_engine_az_run_gen(void) { return 0; }
size_t autotune_engine_get_az_trace(autotune_az_trace_row_t *o, size_t s0, size_t m) { (void)o; (void)s0; (void)m; return 0; }
void autotune_engine_get_coupling_matrix(autotune_coupling_matrix_t *o) { memset(o, 0, sizeof(*o)); }
void autotune_engine_compute_rga(const autotune_coupling_matrix_t *m, autotune_rga_t *o) { (void)m; memset(o, 0, sizeof(*o)); }
bool autotune_az_t_test_bounds(float *d, float *l) { if (d) *d = 0; if (l) *l = 0; return false; }
bool autotune_engine_get_az_result(uint8_t z, az_result_t *o) { (void)z; (void)o; return false; }
bool autotune_engine_accept_allzones(autotune_az_accept_result_t *o) { (void)o; return false; }
az_dismiss_op_t autotune_engine_az_dismiss_op(bool nr) { (void)nr; return AZ_DISMISS_NOT_READY; }
