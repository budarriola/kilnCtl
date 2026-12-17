// Host tests for App/drivers/http/profiles_live_witness_http.c (docs/WITNESS_CONE_PLAN.md sec 5.2, 9.2 "Route", WP9). Its own executable, the
// same "#include the .c directly" convention as test_live_edit_apply.c: the REAL route, the REAL live_profile.c / live_edit_apply.c (so the fork,
// the generation and the HARD validation are exercised for real), the REAL pure witness cores and the REAL witness record (witness_record.c).
// Faked: the executor wrappers (they call the real record directly, without s_exec.lock), the executor's look inputs (heat-work integrals come
// from the real heatwork estimator run over a 60 C/hr cone-6 schedule), the learned-offset store, the event log and the httpd response capture.
#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_err.h"
#include "esp_http_server.h"
#include "hal_kv.h"
#include "cone_table.h"
#include "event_log.h"
#include "heatwork_estimator.h"
#include "profile_executor.h"
#include "profiles_builtin.h"
#include "unit_pref.h"
#include "witness_offsets_store.h"
#include "../drivers/http/profiles_http_internal.h"

#define PROFILE_DECODE_RESULT_SHIM_DECLARED

void unit_pref_fake_set(unit_pref_t pref);

// ---- fakes: blob format, builtins, slots (profiles_http.c is not linked) ----------------------------------------------------------------------
size_t profile_encode_current_blob(const profile_t *profile, void *out, size_t cap)
{
    if (!profile || !out || cap < sizeof(profile_t)) return 0;
    memcpy(out, profile, sizeof(profile_t));
    return sizeof(profile_t);
}
profile_decode_result_t profile_decode_blob(const void *blob, size_t len, profile_t *out, const char **err_reason)
{
    if (!blob || !out || len != sizeof(profile_t)) {
        if (err_reason) *err_reason = "bad length";
        return PROFILE_DECODE_CORRUPT;
    }
    memcpy(out, blob, sizeof(profile_t));
    return PROFILE_DECODE_OK;
}
bool profiles_builtin_id_valid(uint8_t id) { (void)id; return false; }
const builtin_profile_t *profiles_builtin_entry(uint8_t id) { (void)id; return NULL; }
bool profiles_builtin_get(uint8_t id, profile_t *out) { (void)id; (void)out; return false; }

static profile_t g_slot;
static bool g_slot_used;
bool profiles_http_get(uint8_t id, profile_t *out)
{
    if (id != 2 || !g_slot_used || !out) return false;
    *out = g_slot;
    return true;
}

// ---- fake: profiles_validate_candidate (HARD) -- the zone ceiling rule, target AND target + trim less 10 C ------------------------------------
static float g_hard_ceiling_c = 1300.0f;
static char g_validate_err[200]; // the text the fake HARD validation refuses with (empty: its own short text)
static bool g_fail_commit;      // the record refuses commit_look (the firing moved on)
static int g_validate_calls = 0;
bool profiles_validate_candidate(const profile_t *candidate, profile_validate_mode_t mode, char *warnings_json, size_t warnings_json_cap, char *err_msg,
                                 size_t err_cap)
{
    g_validate_calls++;
    TEST_CHECK(mode == PROFILE_VALIDATE_HARD, "the witness apply validates in HARD mode, like the web and LCD edits");
    if (warnings_json && warnings_json_cap) warnings_json[0] = '\0';
    for (uint8_t i = 0; i < candidate->segment_count; i++) {
        if (candidate->segments[i].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) continue;
        float top = candidate->segments[i].target_c;
        for (int z = 0; z < PROFILE_TRIM_ZONES; z++)
            if (i == candidate->trim_seg && candidate->zone_trim_c[z] > 0.0f && candidate->segments[i].target_c + candidate->zone_trim_c[z] > top)
                top = candidate->segments[i].target_c + candidate->zone_trim_c[z] + 10.0f;
        if (top > g_hard_ceiling_c) {
            if (g_validate_err[0]) snprintf(err_msg, err_cap, "%s", g_validate_err);
            else snprintf(err_msg, err_cap, "segment %u target above zone max", (unsigned)(i + 1));
            return false;
        }
    }
    return true;
}

static float g_zone_max[3] = {1300.0f, 1300.0f, 1300.0f};
bool zones_config_get_temp_limits(uint8_t zone_index, float *out_max_temp_c, float *out_min_temp_c)
{
    if (out_max_temp_c) *out_max_temp_c = zone_index < 3 ? g_zone_max[zone_index] : 0.0f;
    if (out_min_temp_c) *out_min_temp_c = 0.0f;
    return zone_index < 3;
}
bool zone_is_on_off(uint8_t zone_index) { (void)zone_index; return false; }
bool zone_is_monitor_only(uint8_t zone_index) { (void)zone_index; return false; }

// ---- fake executor: run state + the REAL witness record -----------------------------------------------------------------------------------------
static witness_record_t g_rec;
static bool g_run;
static profile_exec_witness_in_t g_in;   // template; f/s are filled from g_hw for the frozen cones
static heatwork_state_t g_hw[3];
static profile_executor_live_status_t g_live;
static profile_t g_base;                  // the origin / running profile before any edit

static bool run_ok(void) { return g_run; }

void profile_executor_get_live_status(profile_executor_live_status_t *out) { *out = g_live; }
bool profile_executor_get_running_profile(profile_t *out, uint8_t expect_profile_id)
{
    if (!g_run || expect_profile_id != g_live.profile_id) return false;
    *out = g_base;
    return true;
}
static bool g_snapshot_ok = true; /* false: the executor has no readable record right now */
bool profile_executor_witness_snapshot(witness_rec_snap_t *out)
{
    memset(out, 0, sizeof(*out));
    out->witness_seg = WITNESS_REC_SEG_NONE;
    witness_rec_snapshot(&g_rec, out);
    return g_snapshot_ok;
}
bool profile_executor_witness_setup(uint8_t witness_seg, uint8_t placed_mask, const double lz0[WITNESS_REC_ZONES])
{
    if (!run_ok() || witness_seg >= g_base.segment_count) return false;
    const profile_segment_t *ws = &g_base.segments[witness_seg];
    return witness_rec_setup(&g_rec, witness_seg, (int)ws->dwell_min, ws->target_c, profile_peak_segment_index(&g_base) == (int)witness_seg, placed_mask, lz0);
}
bool profile_executor_witness_infer(int zone, const witness_cone_fit_t fit[WITNESS_SET_CONES], const witness_state_t states[WITNESS_SET_CONES], double l_cur,
                                    witness_inference_t *out, uint32_t *token)
{
    if (token) *token = 0;
    memset(out, 0, sizeof(*out));
    out->status = WITNESS_INF_BAD_INPUT;
    if (!run_ok() || !g_rec.setup) return false;
    witness_rec_infer(&g_rec, zone, fit, states, l_cur, out, token);
    return true;
}
bool profile_executor_witness_zone_input(int zone, bool requested, const witness_inference_t *inf, int n_z, double l_z, witness_zone_in_t *out)
{
    witness_rec_zone_input(&g_rec, zone, requested, inf, n_z, l_z, out);
    return true;
}
bool profile_executor_witness_solve_fill(witness_solve_in_t *out)
{
    witness_rec_solve_fill(&g_rec, out);
    return true;
}
void profile_executor_witness_note_added(int added_min) { if (run_ok()) witness_rec_note_added(&g_rec, added_min); }
bool profile_executor_witness_zone_token(int zone, uint32_t *token)
{
    if (token) *token = 0;
    if (!run_ok() || !g_rec.setup || zone < 0 || zone >= WITNESS_REC_ZONES) return false;
    *token = witness_rec_zone_token(&g_rec, zone);
    return true;
}
bool profile_executor_witness_commit_anchor(int zone, double tx_min, double dt_c, uint32_t token)
{
    return run_ok() && witness_rec_commit_anchor(&g_rec, zone, tx_min, dt_c, token);
}
bool profile_executor_witness_set_pinned(int zone) { return run_ok() && g_rec.setup && witness_rec_set_pinned(&g_rec, zone); }
int profile_executor_witness_freeze_cone_set(const int cones[WITNESS_SET_CONES], uint32_t live_gen)
{
    return run_ok() ? witness_rec_freeze_cone_set(&g_rec, cones, live_gen) : WITNESS_FREEZE_NO_RUN;
}
void profile_executor_witness_note_net(int old_dwell_min, int new_dwell_min) { if (run_ok()) witness_rec_note_net(&g_rec, old_dwell_min, new_dwell_min); }
bool profile_executor_witness_tc_eval(const witness_inference_t *const inf[WITNESS_REC_ZONES], const int n_z[WITNESS_REC_ZONES],
                                      const double l_z[WITNESS_REC_ZONES], witness_tc_out_t *o_ctl, witness_tc_out_t *o_disp, uint32_t *token)
{
    if (token) *token = 0;
    if (!run_ok() || !g_rec.setup) return false;
    witness_rec_tc_eval_ctl(&g_rec, inf, o_ctl);
    if (o_disp) witness_rec_tc_eval_disp(&g_rec, inf, n_z, l_z, o_disp);
    if (token) *token = witness_rec_tc_token(&g_rec);
    return true;
}
bool profile_executor_witness_tc_zone_fill(const witness_tc_out_t *o_ctl, int zone, const witness_inference_t *inf, witness_zone_in_t *zi,
                                           witness_trim_zone_t *tz)
{
    witness_rec_tc_zone_fill(&g_rec, o_ctl, zone, inf, zi, tz);
    return true;
}
bool profile_executor_witness_commit_look(uint32_t tc_token, const uint32_t zone_tok[WITNESS_REC_ZONES], const witness_inference_t *const inf[WITNESS_REC_ZONES],
                                          const int n_z[WITNESS_REC_ZONES], const double l_z[WITNESS_REC_ZONES], double learn_target[WITNESS_REC_ZONES],
                                          bool first_update[WITNESS_REC_ZONES])
{
    return run_ok() && !g_fail_commit && witness_rec_commit_look(&g_rec, tc_token, zone_tok, inf, n_z, l_z, learn_target, first_update);
}
/* decision 70 stubs: the executor wrappers (profile_executor_status.c) over the real record functions; the store hand-off is only counted */
static int g_suspect_persist_calls;
bool profile_executor_witness_note_implausible(const witness_inference_t *const inf[WITNESS_REC_ZONES], const int n_z[WITNESS_REC_ZONES],
                                               const double l_z[WITNESS_REC_ZONES])
{
    return run_ok() && witness_rec_note_implausible(&g_rec, inf, n_z, l_z);
}
void profile_executor_witness_suspect_persist(void)
{
    if (g_rec.suspect_dirty) g_suspect_persist_calls++;
    g_rec.suspect_dirty = false;
}
uint64_t profile_executor_run_key(void) { return ((uint64_t)7u << 32) | 1800000000u; }
bool profile_executor_witness_tc_summary(witness_tc_sum_t *latest, witness_tc_sum_t *run)
{
    if (latest) memset(latest, 0, sizeof(*latest));
    if (run) memset(run, 0, sizeof(*run));
    if (!g_rec.tc_seen) return false;
    if (latest) *latest = g_rec.tc_last;
    if (run) *run = g_rec.tc_run;
    return true;
}
bool profile_executor_witness_spend_learned_start(bool any_placed_learned)
{
    return run_ok() && witness_rec_spend_learned_start(&g_rec, any_placed_learned, g_in.dwelling, (int)g_in.segment_index);
}
bool profile_executor_witness_take_learned_start(bool any_placed_learned)
{
    return run_ok() && witness_rec_take_learned_start(&g_rec, any_placed_learned, g_in.dwelling, (int)g_in.segment_index);
}
bool profile_executor_witness_set_lz0(int zone, double lz0) { return run_ok() && witness_rec_set_lz0(&g_rec, zone, lz0); }
bool profile_executor_witness_look_inputs(const int8_t cone_set[WITNESS_SET_CONES], profile_exec_witness_in_t *out)
{
    *out = g_in;
    out->run_ok = g_run;
    for (int z = 0; z < 3; z++)
        for (int k = 0; k < WITNESS_SET_CONES; k++) {
            const int c = cone_set[k];
            out->z[z].f[k] = c >= 0 ? g_hw[z].f[c] : 0.0;
            out->z[z].s[k] = c >= 0 ? g_hw[z].s[c] : 0.0;
        }
    return g_run;
}

// ---- fake: learned-offset store -------------------------------------------------------------------------------------------------------------------
static float g_store_l[3];
static int g_store_n[3];
static bool g_store_fail;
static bool g_store_fail_unchanged; // LOW-5: a write failure where the RAM table already held the value (ram_changed false)
static int g_store_writes;
static bool g_store_ready = true;
bool witness_offsets_ready(void) { return g_store_ready; }
static bool g_store_recovers; // can_persist's one start attempt succeeds (the file is read now)
static int g_store_start_tries;
bool witness_offsets_can_persist(void)
{
    g_store_start_tries++;
    if (g_store_recovers) g_store_ready = true;
    return g_store_ready;
}
double profile_executor_witness_learn_target_preview(int zone, const witness_inference_t *inf)
{
    return run_ok() ? witness_rec_learn_target_preview(&g_rec, zone, inf) : NAN;
}
bool witness_offsets_get(uint8_t zone, float *l, int *n)
{
    if (!g_store_ready || zone >= 3 || g_store_n[zone] <= 0) return false;
    *l = g_store_l[zone];
    *n = g_store_n[zone];
    return true;
}
// WP8b M3: the RAM table is updated first; a failing write returns the error with ram_changed true.
esp_err_t witness_offsets_set_ex(uint8_t zone, float l, int n, bool *ram_changed)
{
    if (ram_changed) *ram_changed = false;
    if (zone >= 3) return ESP_ERR_INVALID_ARG;
    if (!g_store_ready) return ESP_ERR_INVALID_STATE; // the real store: an unread file changes nothing
    g_store_l[zone] = l;
    g_store_n[zone] = n;
    g_store_writes++;
    if (ram_changed) *ram_changed = !g_store_fail_unchanged;
    return g_store_fail ? ESP_FAIL : ESP_OK;
}
esp_err_t witness_offsets_set(uint8_t zone, float l, int n)
{
    return witness_offsets_set_ex(zone, l, n, NULL);
}

// ---- fake: event log ------------------------------------------------------------------------------------------------------------------------------
static int g_ev_count[40];
static char g_ev_last_note[40][24];
esp_err_t event_log_emit(log_store_kind_t kind, event_log_severity_t severity, event_log_source_t source, event_log_code_t code, uint8_t zone, int32_t arg,
                         const char *note)
{
    (void)kind; (void)severity; (void)source; (void)zone; (void)arg;
    if ((int)code >= 0 && (int)code < 40) {
        g_ev_count[(int)code]++;
        snprintf(g_ev_last_note[(int)code], sizeof(g_ev_last_note[0]), "%s", note ? note : "");
    }
    return ESP_OK;
}

// ---- fakes: http_auth_http.h, restore fence, response capture ------------------------------------------------------------------------------------
esp_err_t kiln_http_register(httpd_handle_t server, const httpd_uri_t *uri_handler) { (void)server; (void)uri_handler; return ESP_OK; }
static bool s_restore_in_flight;
static int s_refusals;
bool backup_import_restore_in_flight(void) { return s_restore_in_flight; }
esp_err_t system_mode_gate_http_send_refusal(httpd_req_t *req, const char *reason) { (void)req; (void)reason; s_refusals++; return ESP_OK; }

static const char *s_body_ptr;
static size_t s_body_len, s_body_pos;
static char s_resp_status[32];
static char s_resp_body[6000];
int httpd_req_recv(httpd_req_t *r, char *buf, size_t buf_len)
{
    (void)r;
    size_t remaining = s_body_len - s_body_pos;
    size_t n = remaining < buf_len ? remaining : buf_len;
    if (n == 0) return 0;
    memcpy(buf, s_body_ptr + s_body_pos, n);
    s_body_pos += n;
    return (int)n;
}
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *type) { (void)r; (void)type; return ESP_OK; }
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *status)
{
    (void)r;
    snprintf(s_resp_status, sizeof(s_resp_status), "%s", status ? status : "");
    return ESP_OK;
}
esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, long long buf_len)
{
    (void)r;
    size_t n = buf && buf_len > 0 ? (size_t)buf_len : 0;
    if (n >= sizeof(s_resp_body)) n = sizeof(s_resp_body) - 1;
    memcpy(s_resp_body, buf, n);
    s_resp_body[n] = '\0';
    return ESP_OK;
}
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s)
{
    (void)r;
    snprintf(s_resp_body, sizeof(s_resp_body), "%s", s ? s : "");
    return ESP_OK;
}

#define asm(x)
#include "../drivers/persist/live_profile.c"
#include "stubs/flash_hop_host_stub.h"
#include "../drivers/http/live_edit_apply.c"
#include "../drivers/http/profiles_live_witness_http.c"
static dashboard_witness_extra_fn g_extra_fn;
void dashboard_json_set_witness_extra(dashboard_witness_extra_fn fn) { g_extra_fn = fn; }
#undef asm

// ---------------------------------------------------------------------------------------------------------------------------------------------------

#define PEAK_SEG 1
#define PEAK_C 1222.0f
#define DWELL0 20

#ifdef _WIN32
#include <direct.h>
#define CFGM_MKDIR(p) _mkdir(p)
#define CFGM_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define CFGM_MKDIR(p) mkdir((p), 0755)
#define CFGM_RMDIR(p) rmdir(p)
#endif
#include "cfg_fs.h"

bool uart_bridge_ext_flash_worker_started(void) { return true; }

static void mount_fresh_cfg_scratch(void)
{
    static const char *const scratch = "cfg_fs_test_live_witness_http";
    static const char *const files[] = {"prof_live_rec.bin", "prof_live_work.bin"};
    cfg_fs_deinit();
    for (size_t i = 0; i < 2; i++) {
        char path[600];
        snprintf(path, sizeof(path), "%s/.tmp/%s", scratch, files[i]);
        remove(path);
        snprintf(path, sizeof(path), "%s/%s", scratch, files[i]);
        remove(path);
    }
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s/.tmp", scratch);
    CFGM_RMDIR(tmp);
    CFGM_RMDIR(scratch);
    CFGM_MKDIR(scratch);
    (void)cfg_fs_init(scratch, NULL);
}

// Heat work of a 20 -> 600 C @150 -> 1222 C @60 firing, then `dwell_s` seconds at the peak (cone-6 class), per zone with a constant temperature shift.
static void build_hw(heatwork_state_t *hw, double shift_c, int dwell_s)
{
    heatwork_reset(hw);
    double t = 20.0;
    while (t < 600.0) {
        t += 150.0 * 10.0 / 3600.0;
        heatwork_accumulate(hw, (float)(t + shift_c), true, 10.0f, true);
    }
    while (t < (double)PEAK_C) {
        t += 60.0 * 10.0 / 3600.0;
        heatwork_accumulate(hw, (float)(t + shift_c), true, 10.0f, true);
    }
    for (int s = 0; s < dwell_s; s += 10) heatwork_accumulate(hw, (float)(PEAK_C + shift_c), true, 10.0f, true);
}

static void make_base(profile_t *p)
{
    memset(p, 0, sizeof(*p));
    strncpy(p->name, "Cone6", sizeof(p->name) - 1);
    p->zone_mask = 0x7;
    p->segment_count = 2;
    p->segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    p->segments[0].target_c = 600.0f;
    p->segments[0].ramp_c_per_hr = 150.0f;
    p->segments[0].dwell_min = 0;
    p->segments[1].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    p->segments[1].target_c = PEAK_C;
    p->segments[1].ramp_c_per_hr = 60.0f;
    p->segments[1].dwell_min = DWELL0;
    p->trim_seg = PROFILE_TRIM_SEG_NONE;
}

static void reset_world(int dwell_s)
{
    char err[128];
    live_profile_clear(err, sizeof(err));
    make_base(&g_base);
    g_slot = g_base;
    g_slot_used = true;
    memset(&g_live, 0, sizeof(g_live));
    g_live.active = true;
    g_live.profile_id = 2;
    g_live.segment_index = PEAK_SEG;
    g_run = true;
    witness_rec_reset(&g_rec, false, 7);
    witness_rec_set_origin_peak(&g_rec, DWELL0, PEAK_C);
    memset(&g_in, 0, sizeof(g_in));
    g_in.run_ok = true;
    g_in.profile_id = 2;
    g_in.segment_index = PEAK_SEG;
    g_in.dwelling = true;
    g_in.segment_elapsed_s = (float)dwell_s;
    for (int z = 0; z < 3; z++) {
        g_in.z[z].active = g_in.z[z].ok = g_in.z[z].relay_driving = g_in.z[z].mean_valid = g_in.z[z].duty_valid = true;
        g_in.z[z].mean_c = PEAK_C;
        g_in.z[z].duty_mean = 0.5f;
        g_in.z[z].max_temp_c = 1300.0f;
        for (int j = 0; j < WITNESS_REC_ZONES; j++) g_in.z[z].coupling[j] = NAN;
        build_hw(&g_hw[z], 0.0, dwell_s);
    }
    memset(g_store_l, 0, sizeof(g_store_l));
    memset(g_store_n, 0, sizeof(g_store_n));
    g_store_fail = false;
    g_store_ready = true;
    g_store_recovers = false;
    g_store_start_tries = 0;
    g_store_writes = 0;
    memset(g_ev_count, 0, sizeof(g_ev_count));
    g_hard_ceiling_c = 1300.0f;
    g_validate_calls = 0;
    s_restore_in_flight = false;
    s_refusals = 0;
    memset(s_undo, 0, sizeof(s_undo));
    memset(s_anchor, 0, sizeof(s_anchor));
}

static bool nothing_pending(void)
{
    live_edit_record_t rec;
    return !live_profile_load_record(&rec) || !rec.pending;
}

static int post(const char *body)
{
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = (long long)strlen(body);
    s_body_ptr = body;
    s_body_len = strlen(body);
    s_body_pos = 0;
    strcpy(s_resp_status, "200 OK");
    s_resp_body[0] = '\0';
    (void)api_profile_live_witness_post_handler(&req);
    return atoi(s_resp_status) ? atoi(s_resp_status) : 200;
}

static bool body_has(const char *needle) { return strstr(s_resp_body, needle) != NULL; }

// the integer after `key` in the last answer (-99999 when absent)
static long jint(const char *key)
{
    const char *p = strstr(s_resp_body, key);
    if (!p) return -99999;
    return strtol(p + strlen(key), NULL, 10);
}

static void do_setup(const char *zones)
{
    char b[96];
    snprintf(b, sizeof(b), "action=setup&zones=%s&control=all&expect_cones=6,7,8", zones);
    (void)post(b);
}

static unsigned cur_seq(void)
{
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    return s.seq;
}

static int working_dwell(void)
{
    profile_t p;
    uint32_t g;
    if (!live_profile_load_working_gen(&p, &g)) return -1;
    return (int)p.segments[PEAK_SEG].dwell_min;
}

// obs for zone 1 only with these states
static void body_look(char *out, size_t cap, const char *action, const char *obs, unsigned seq, int plan_kind, int expect_dwell, const char *expect_trims,
                      unsigned long gen)
{
    const char *pn = plan_kind == WITNESS_PLAN_HOLD ? "hold" : plan_kind == WITNESS_PLAN_TRIM ? "trim" : plan_kind == WITNESS_PLAN_TRIM_HOLD ? "trim_hold" : "";
    if (pn[0])
        snprintf(out, cap, "action=%s&obs=%s&seq=%u&gen=%lu&expect_dwell_min=%d&expect_trims=%s&plan=%s", action, obs, seq, gen, expect_dwell, expect_trims, pn);
    else
        snprintf(out, cap, "action=%s&obs=%s&seq=%u&gen=%lu&expect_dwell_min=%d&expect_trims=%s", action, obs, seq, gen, expect_dwell, expect_trims);
}

static void print_if_verbose(const char *tag)
{
    if (getenv("WP9_VERBOSE")) printf("    [%s] %s :: %s\n", tag, s_resp_status, s_resp_body);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------

static void test_setup(void)
{
    TEST_SECTION("setup: zone gate, validity, cone set, seq");
    reset_world(600);
    TEST_CHECK(post("action=setup&control=all") == 400 && body_has("\"error_code\":\"no_zone\""), "setup with no zone chosen is refused, never zone 0");
    TEST_CHECK(post("action=setup&zones=&control=all") == 400, "empty zones refused");
    TEST_CHECK(post("action=setup&zones=7") == 400, "zone 7 refused");
    g_in.z[1].ok = false;
    TEST_CHECK(post("action=setup&zones=1") == 409 && body_has("zone_invalid"), "a faulted zone cannot carry a set");
    g_in.z[1].ok = true;
    TEST_CHECK(post("action=setup&zones=0,1,2&control=1&expect_cones=6,7,8") == 200, "setup accepted");
    print_if_verbose("setup");
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(s.setup && s.cones_frozen && s.witness_seg == PEAK_SEG, "the record is set up with frozen cones at the peak");
    TEST_CHECK(s.z[0].placed && s.z[1].placed && s.z[2].placed && s.pinned_zone == 1, "three sets, pinned to zone 1");
    TEST_CHECK(body_has("\"temp_unit\":\"C\""), "temp_unit named, C");
    TEST_CHECK(post("action=bogus") == 400, "unknown action 400");
    TEST_CHECK(post("action=setup&zones=0,1&control=2") == 400, "control must be one of the chosen zones");
    TEST_CHECK(nothing_pending(), "setup never forks");
    g_run = false;
    TEST_CHECK(post("action=setup&zones=0") == 409 && body_has("not_running"), "no run: 409 not_running");
    g_run = true;
    reset_world(600); // a fresh record: nothing set up
    s_restore_in_flight = true;
    (void)post("action=setup&zones=0,1,2&expect_cones=6,7,8");
    TEST_CHECK(s_refusals == 1, "a restore in flight is refused by the fence (its refusal helper answered)");
    witness_rec_snap_t fs;
    profile_executor_witness_snapshot(&fs);
    TEST_CHECK(!fs.setup && g_store_writes == 0, "and the setup did not run");
    s_restore_in_flight = false;
    TEST_CHECK(post("action=setup&zones=0,1,2&expect_cones=6,7,8") == 200 && s_refusals == 1, "without the restore the same request is served");
}

static void show_f(void)
{
    if (!getenv("WP9_VERBOSE")) return;
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    for (int k = 0; k < 3; k++)
        printf("    cone %s: F=%.3f S=%.4f\n", cone_table_get(s.cone_set[k])->cone_label, g_hw[1].f[s.cone_set[k]], g_hw[1].s[s.cone_set[k]]);
}

static void test_preview_is_read_only(void)
{
    TEST_SECTION("preview: no side effects; zone gate; stale seq");
    reset_world(600);
    do_setup("0,1,2");
    show_f();
    const unsigned seq0 = cur_seq();
    char b[400];
    TEST_CHECK(post("action=preview&seq=3") == 400 && body_has("no_obs"), "preview with no obs refused (no default zone)");
    body_look(b, sizeof(b), "preview", "1:3,2,0", seq0, -1, 0, "0,0,0", 0);
    int st = post(b);
    print_if_verbose("preview");
    TEST_CHECK(st == 200 && body_has("\"ok\":true"), "preview answers");
    TEST_CHECK(body_has("\"plans\":[") && body_has("\"temp_unit\":\"C\""), "plans and temp_unit");
    TEST_CHECK(cur_seq() == seq0, "a preview never bumps the record");
    TEST_CHECK(nothing_pending() && working_dwell() == -1, "a preview never forks");
    TEST_CHECK(g_ev_count[EVENT_CODE_FIRING_WITNESS] == 0 && g_store_writes == 0, "a preview logs nothing and persists nothing");
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(!s.z[1].observed && !g_rec.tc_seen && g_rec.odd_mask == 0, "a preview observes nothing and latches nothing");
    body_look(b, sizeof(b), "preview", "1:3,2,0", seq0 + 5, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 409 && body_has("\"error_code\":\"stale\""), "a seq the page never saw is stale");
    body_look(b, sizeof(b), "preview", "1:0,2,3", seq0, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 400 && body_has("\"error_code\":\"order\""), "a hotter cone more bent than a cooler one is the order refusal");
    body_look(b, sizeof(b), "preview", "3:3,2,0", seq0, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 400, "zone 3 is not a zone");
}

static void test_apply_lengthens_within_caps(void)
{
    TEST_SECTION("apply: a lengthening goes through the core, the record and the store; caps hold");
    reset_world(600);
    do_setup("0,1,2");
    char b[400];
    const unsigned seq0 = cur_seq();
    body_look(b, sizeof(b), "preview", "0:3,2,0;1:3,2,0;2:3,2,0", seq0, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "preview");
    print_if_verbose("preview3");
    const long rec_dwell = jint("\"dwell_new_min\":");
    const unsigned long gen = (unsigned long)live_profile_generation();
    body_look(b, sizeof(b), "apply", "0:3,2,0;1:3,2,0;2:3,2,0", seq0, WITNESS_PLAN_HOLD, (int)rec_dwell, "0,0,0", gen);
    const int st = post(b);
    print_if_verbose("apply");
    TEST_CHECK(st == 200 && body_has("\"applied\":true"), "apply accepted");
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(s.z[0].observed && s.z[1].observed && s.z[2].observed, "the looks were committed to the record");
    TEST_CHECK(s.seq != seq0, "the record seq moved");
    const int nd = working_dwell();
    TEST_CHECK(nd >= DWELL0, "the working copy holds the new dwell");
    TEST_CHECK(nd - DWELL0 <= WITNESS_ADD_MAX_MIN, "one correction adds at most 45 min (decisions 53, 59)");
    TEST_CHECK(s.added_min == (nd > DWELL0 ? nd - DWELL0 : 0), "the added minutes are spent from the firing headroom");
    TEST_CHECK(g_ev_count[EVENT_CODE_FIRING_WITNESS] == 3, "one WITNESS event per observed set");
    TEST_CHECK(body_has("\"saved\":true"), "learned offsets persisted");
    TEST_CHECK(body_has("\"followup_min\":0"), "a healthy look schedules no follow-up (decision 69)");
    TEST_CHECK(g_validate_calls >= 1 || nd == DWELL0, "a change went through HARD validation");
}

static void test_stale_refusals(void)
{
    TEST_SECTION("apply: stale expectations, generation, seq and duplicate looks are refused and leave everything untouched");
    reset_world(600);
    do_setup("0,1,2");
    char b[400];
    const unsigned seq0 = cur_seq();
    const char *obs = "0:3,2,0;1:3,2,0;2:3,2,0";
    body_look(b, sizeof(b), "preview", obs, seq0, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "preview");
    const int good = (int)jint("\"dwell_new_min\":");
    const unsigned long gen = (unsigned long)live_profile_generation();
    // 1. expect_dwell_min far from the recomputed value
    body_look(b, sizeof(b), "apply", obs, seq0, WITNESS_PLAN_HOLD, good + 5, "0,0,0", gen);
    TEST_CHECK(post(b) == 409 && body_has("\"error_code\":\"stale\""), "a dwell more than 1 min from the expectation is stale");
    TEST_CHECK(cur_seq() == seq0 && nothing_pending(), "a stale apply changes nothing");
    // 2. expect_trims more than 0.5 C away
    body_look(b, sizeof(b), "apply", obs, seq0, WITNESS_PLAN_HOLD, good, "3,0,0", gen);
    TEST_CHECK(post(b) == 409 && body_has("\"error_code\":\"stale\""), "a trim more than 0.5 C from the expectation is stale");
    TEST_CHECK(cur_seq() == seq0 && nothing_pending(), "nothing changed");
    // 3. generation moved
    body_look(b, sizeof(b), "apply", obs, seq0, WITNESS_PLAN_HOLD, good, "0,0,0", gen + 1);
    TEST_CHECK(post(b) == 409 && body_has("working copy changed elsewhere"), "a stale generation answers the shared LIVE_GEN_STALE_MSG");
    // 4. a re-setup stales the preview
    do_setup("0,1,2");
    body_look(b, sizeof(b), "apply", obs, seq0, WITNESS_PLAN_HOLD, good, "0,0,0", gen);
    TEST_CHECK(post(b) == 409 && body_has("\"error_code\":\"stale\""), "setup stales a preview (seq moved)");
    TEST_CHECK(nothing_pending(), "nothing forked");
    // 5. the apply that goes through cannot be replayed: the duplicate carries the old seq
    const unsigned seq1 = cur_seq();
    body_look(b, sizeof(b), "preview", obs, seq1, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "preview after re-setup");
    const int good1 = (int)jint("\"dwell_new_min\":");
    const unsigned long gen1 = (unsigned long)live_profile_generation();
    body_look(b, sizeof(b), "apply", obs, seq1, WITNESS_PLAN_HOLD, good1, "0,0,0", gen1);
    TEST_CHECK(post(b) == 200, "first apply goes through");
    const int after_first = working_dwell();
    const unsigned seq2 = cur_seq();
    TEST_CHECK(post(b) == 409 && body_has("\"error_code\":\"stale\""), "the same apply again is refused (old seq / old generation)");
    TEST_CHECK(working_dwell() == after_first && cur_seq() == seq2, "a duplicate changes nothing");
    // 6. a token taken before a Change-sets re-freeze is refused by the record itself: replay the commit with an old tc token
    witness_inference_t inf[3];
    memset(inf, 0, sizeof(inf));
    const witness_inference_t *infp[WITNESS_REC_ZONES] = {NULL, NULL, NULL, NULL};
    int n_z[WITNESS_REC_ZONES] = {0};
    double l_z[WITNESS_REC_ZONES] = {0};
    witness_tc_out_t oc, od;
    uint32_t tok = 0;
    (void)profile_executor_witness_tc_eval(infp, n_z, l_z, &oc, &od, &tok);
    do_setup("0,1,2");
    uint32_t zt[WITNESS_REC_ZONES] = {0};
    double lt[WITNESS_REC_ZONES];
    bool fu[WITNESS_REC_ZONES];
    TEST_CHECK(!profile_executor_witness_commit_look(tok, zt, infp, n_z, l_z, lt, fu), "a commit with a tc token from before the re-setup is refused");
}

static void test_record_only_never_forks(void)
{
    TEST_SECTION("apply: a record-only look commits to the record but never calls the live-edit core");
    reset_world(600);
    do_setup("1");
    char b[400];
    const unsigned seq0 = cur_seq();
    // search the state triples for one whose preview is a no-change look
    char obs[40] = "";
    int nd = -1;
    for (int a = 0; a < 4 && !obs[0]; a++)
        for (int c = a; c < 4 && !obs[0]; c++)
            for (int d = c; d < 4 && !obs[0]; d++) {
                char o[40];
                snprintf(o, sizeof(o), "1:%d,%d,%d", a, c, d);
                body_look(b, sizeof(b), "preview", o, seq0, -1, 0, "0,0,0", 0);
                if (post(b) == 200 && body_has("\"change\":false")) {
                    snprintf(obs, sizeof(obs), "%s", o);
                    nd = (int)jint("\"dwell_new_min\":");
                }
            }
    TEST_CHECK(obs[0] != '\0', "some look is a no-change look");
    if (!obs[0]) return;
    witness_rec_snap_t s;
    const unsigned long gen = (unsigned long)live_profile_generation();
    g_validate_calls = 0;
    body_look(b, sizeof(b), "apply", obs, seq0, -1, nd, "0,0,0", gen);
    int rc = post(b);
    print_if_verbose("rec-only apply");
    TEST_CHECK(rc == 200, "record-only apply accepted without a plan");
    TEST_CHECK(nothing_pending(), "a record-only apply never forks (no pending working copy)");
    TEST_CHECK(g_validate_calls == 0, "the core (and its HARD validation) was never called");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(s.seq != seq0, "the look was still committed (seq moved; a look-again look does not set observed)");
    TEST_CHECK(g_ev_count[EVENT_CODE_FIRING_WITNESS] == 1, "and logged");
}

static void test_hard_validation_refuses(void)
{
    TEST_SECTION("apply: HARD validation in the core refuses and leaves no pending working copy, no commit");
    reset_world(600);
    do_setup("0,1,2");
    char b[400];
    const unsigned seq0 = cur_seq();
    const char *obs = "0:3,2,0;1:3,2,0;2:3,2,0";
    body_look(b, sizeof(b), "preview", obs, seq0, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "preview");
    const int nd = (int)jint("\"dwell_new_min\":");
    TEST_CHECK(nd != DWELL0, "this look changes the hold (precondition)");
    const unsigned long gen = (unsigned long)live_profile_generation();
    g_hard_ceiling_c = 1000.0f; // the zone ceiling dropped below the peak: HARD refuses the candidate
    body_look(b, sizeof(b), "apply", obs, seq0, WITNESS_PLAN_HOLD, nd, "0,0,0", gen);
    TEST_CHECK(post(b) == 409 && body_has("\"error_code\":\"core\""), "the core's HARD refusal is a 409 core");
    TEST_CHECK(nothing_pending(), "a refused apply leaves no pending working copy");
    TEST_CHECK(cur_seq() == seq0 && !g_rec.z[1].observed, "a refused apply commits nothing to the record");
    TEST_CHECK(g_store_writes == 0 && g_ev_count[EVENT_CODE_FIRING_WITNESS] == 0, "and persists / logs nothing");
}

// one look of all three zones; returns the apply's HTTP status (the preview must be 200), the working dwell afterwards in *dwell_after
static int cap_look(const char *states, int *dwell_after)
{
    char o[120], b[400];
    snprintf(o, sizeof(o), "0:%s;1:%s;2:%s", states, states, states);
    body_look(b, sizeof(b), "preview", o, cur_seq(), -1, 0, "0,0,0", 0);
    const int pst = post(b);
    TEST_CHECK(pst == 200, "the preview answers 200 (the scenario is not a refusal)");
    const int nd = (int)jint("\"dwell_new_min\":");
    const unsigned seq = cur_seq();
    body_look(b, sizeof(b), "apply", o, seq, WITNESS_PLAN_HOLD, nd, "0,0,0", (unsigned long)live_profile_generation());
    const int st = post(b);
    *dwell_after = working_dwell() < 0 ? DWELL0 : working_dwell();
    return st;
}

static void test_firing_cap_through_http(void)
{
    TEST_SECTION("apply: the 45 min per correction and 120 min per firing caps hold through HTTP");
    reset_world(300);
    do_setup("0,1,2");
    int d1 = 0, d2 = 0, d3 = 0;
    TEST_CHECK(cap_look("3,0,0", &d1) == 200 && d1 > DWELL0 && d1 - DWELL0 <= WITNESS_ADD_MAX_MIN, "apply 1 adds minutes (at most 45)");
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    const int added1 = s.added_min;
    TEST_CHECK(added1 == d1 - DWELL0, "the record counted exactly what apply 1 added");
    // the firing already spent most of its headroom (earlier corrections): 7 min are left
    profile_executor_witness_note_added(WITNESS_FIRING_ADD_MAX_MIN - added1 - 7);
    TEST_CHECK(cap_look("1,0,0", &d2) == 200 && d2 > d1, "apply 2 still adds minutes");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(d2 - d1 == 7, "but only what is left of the firing's headroom (7 min), though the look asked for more");
    TEST_CHECK(s.added_min == WITNESS_FIRING_ADD_MAX_MIN && s.headroom_min == 0, "the firing's added minutes reached 120");
    (void)cap_look("1,0,0", &d3);
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(d3 <= d2 && s.added_min == WITNESS_FIRING_ADD_MAX_MIN, "then it stopped: nothing more is added");
}

// trims_c of the k-th plan (0 hold, 1 trim, 2 trim_hold) of the last answer; false when absent
static bool plan_trims(int k, double t[3])
{
    const char *p = s_resp_body;
    for (int i = 0; i <= k; i++) {
        p = strstr(p, "\"trims_c\":[");
        if (!p) return false;
        p += strlen("\"trims_c\":[");
        if (i == k) {
            char *e = NULL;
            for (int z = 0; z < 3; z++) {
                t[z] = strtod(p, &e);
                p = e + 1;
            }
            return true;
        }
    }
    return false;
}

static void test_ahead_rule_through_http(void)
{
    TEST_SECTION("preview and apply: a zone flagged AHEAD is never raised by any plan (decision 68, M1)");
    reset_world(900);
    // zone 0's thermocouple reads 25 C low: its cones are far ahead of its estimate; its neighbours match
    build_hw(&g_hw[0], -25.0, 900);
    do_setup("0,1,2");
    char b[400];
    const unsigned seq = cur_seq();
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    heatwork_state_t truth; // the physical cones: what every zone's cones actually look like
    build_hw(&truth, 0.0, 900);
    int c[3];
    for (int k = 0; k < 3; k++) c[k] = (int)witness_state_from_f(truth.f[s.cone_set[k]]);
    char obs[80];
    snprintf(obs, sizeof(obs), "0:%d,%d,%d;1:%d,%d,%d;2:%d,%d,%d", c[0], c[1], c[2], c[0], c[1], c[2], c[0], c[1], c[2]);
    body_look(b, sizeof(b), "preview", obs, seq, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "preview with one low-reading zone");
    print_if_verbose("ahead preview");
    TEST_CHECK(body_has("\"reason\":\"ahead\"") && body_has("\"zone\":0,\"reason\":\"ahead\""), "zone 0 is flagged AHEAD in tc_suspect");
    double t[3];
    int valid_plans_with_trims = 0;
    for (int k = 0; k < 3; k++) {
        TEST_CHECK(plan_trims(k, t), "every plan lists its trims");
        TEST_CHECK(t[0] <= 0.0 + 1e-6, "no plan raises the AHEAD-flagged zone 0");
        if (k == 2 && (t[1] > 0.0 || t[2] > 0.0)) valid_plans_with_trims++;
    }
    TEST_CHECK(valid_plans_with_trims == 1, "(the trim_hold plan does raise the other zones: the scenario is not vacuous)");
    plan_trims(2, t);
    const double t1 = t[1], t2 = t[2];
    char trims[60];
    snprintf(trims, sizeof(trims), "%.2f,%.2f,%.2f", t[0], t[1], t[2]);
    const int nd = (int)jint("\"dwell_new_min\":"); // the recommended plan's dwell: trim_hold keeps it here
    (void)nd;
    plan_trims(2, t);
    // the apply of the trim + hold plan: the working copy's zone 0 trim is not raised
    {
        const char *p = strstr(s_resp_body, "\"plan\":\"trim_hold\"");
        const int pd = p ? (int)strtol(strstr(p, "\"dwell_new_min\":") + strlen("\"dwell_new_min\":"), NULL, 10) : DWELL0;
        body_look(b, sizeof(b), "apply", obs, seq, WITNESS_PLAN_TRIM_HOLD, pd, trims, (unsigned long)live_profile_generation());
        const int st = post(b);
        print_if_verbose("ahead apply");
        TEST_CHECK(st == 200, "the trim + hold plan applies");
        profile_t wk;
        uint32_t g;
        TEST_CHECK(live_profile_load_working_gen(&wk, &g), "a working copy exists");
        TEST_CHECK(wk.zone_trim_c[0] <= 0.0f, "the AHEAD-flagged zone's trim is not raised in the working copy");
        TEST_CHECK(fabs(wk.zone_trim_c[1] - t1) < 0.01 && fabs(wk.zone_trim_c[2] - t2) < 0.01, "the other zones took the plan's raise");
    }
}

static void test_resetup_keeps_cone_set(void)
{
    TEST_SECTION("setup: a re-setup after the firing gained minutes keeps the cone set (H1: the origin schedule, never the working copy's hold)");
    reset_world(300);
    do_setup("0,1,2");
    witness_rec_snap_t a, b2;
    profile_executor_witness_snapshot(&a);
    TEST_CHECK(a.cones_frozen, "the set is frozen");
    int d1 = 0;
    TEST_CHECK(cap_look("3,0,0", &d1) == 200 && d1 > DWELL0, "a lengthening look went through (the working copy's hold grew)");
    do_setup("0,1,2");
    profile_executor_witness_snapshot(&b2);
    TEST_CHECK(b2.cone_set[0] == a.cone_set[0] && b2.cone_set[1] == a.cone_set[1] && b2.cone_set[2] == a.cone_set[2],
               "Change sets / re-setup after the look: the set is unchanged");
    TEST_CHECK(body_has("\"cone_set\":[29,30,31]"), "and it is the physical set of the origin schedule");
}

static void test_store_not_ready(void)
{
    TEST_SECTION("learned store not read yet: no learning write, L_z0 kept, not an invalidation (M4)");
    reset_world(600);
    for (int z = 0; z < 3; z++) {
        g_store_l[z] = 5.0f;
        g_store_n[z] = 3;
    }
    do_setup("0,1,2");
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(fabsf(s.z[1].lz0 - 5.0f) < 1e-4f, "L_z0 = 5 taken at setup");
    g_store_ready = false; // the file was never read: get answers nothing for every zone
    char b[400];
    const char *obs = "0:3,2,0;1:3,2,0;2:3,2,0";
    unsigned seq = cur_seq();
    body_look(b, sizeof(b), "preview", obs, seq, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "a preview while the store is not ready");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(fabsf(s.z[0].lz0 - 5.0f) < 1e-4f && fabsf(s.z[1].lz0 - 5.0f) < 1e-4f && fabsf(s.z[2].lz0 - 5.0f) < 1e-4f, "L_z0 is kept (no invalidation)");
    seq = cur_seq();
    const int nd = (int)jint("\"dwell_new_min\":");
    body_look(b, sizeof(b), "apply", obs, seq, WITNESS_PLAN_HOLD, nd, "0,0,0", (unsigned long)live_profile_generation());
    TEST_CHECK(post(b) == 200 && body_has("\"saved\":false"), "the apply answers saved:false");
    TEST_CHECK(g_store_writes == 0, "no learning write was attempted");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(fabsf(s.z[1].lz0 - 5.0f) < 1e-4f, "L_z0 still 5");
    // a real mismatch: the store is read and the zone's offset is gone (a calibration change cleared it)
    g_store_ready = true;
    g_store_n[1] = 0;
    g_store_l[1] = 0.0f;
    seq = cur_seq();
    body_look(b, sizeof(b), "preview", "0:3,2,0;2:3,2,0", seq, -1, 0, "0,0,0", 0);
    (void)post(b);
    TEST_CHECK(jint("\"seq\":") == (long)cur_seq(), "L2: the answer carries the seq AFTER the invalidation reset moved it");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(s.z[1].lz0 == 0.0f && fabsf(s.z[0].lz0 - 5.0f) < 1e-4f, "with the store read, the cleared zone's L_z0 is reset and the others keep theirs");
    // reset_learned while not ready: saved:false and L_z0 untouched
    g_store_ready = false;
    g_store_fail = true;
    TEST_CHECK(post("action=reset_learned&zone=0") == 200 && body_has("\"saved\":false"), "reset_learned with a failing store says saved:false");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(fabsf(s.z[0].lz0 - 5.0f) < 1e-4f, "and L_z0 did not follow a write that did not happen");
}

static void test_learn_undo_reset(void)
{
    TEST_SECTION("learn_undo / reset_learned: zone gate, one level, L_z0 follows, saved flag");
    reset_world(600);
    do_setup("0,1,2");
    TEST_CHECK(post("action=reset_learned") == 400 && body_has("no_zone"), "reset_learned with no zone is refused (never zone 0)");
    TEST_CHECK(post("action=learn_undo") == 400, "learn_undo with no zone refused");
    TEST_CHECK(post("action=learn_undo&zone=1") == 409 && body_has("no_undo"), "nothing to undo yet");
    g_store_l[1] = 6.0f;
    g_store_n[1] = 3;
    (void)profile_executor_witness_set_lz0(1, 6.0);
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(fabsf(s.z[1].lz0 - 6.0f) < 1e-4f, "L_z0 is 6 before the reset");
    const unsigned seq0 = cur_seq();
    TEST_CHECK(post("action=reset_learned&zone=1") == 200, "reset_learned accepted");
    TEST_CHECK(g_store_n[1] == 0 && g_store_l[1] == 0.0f, "the learned offset is cleared");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(s.z[1].lz0 == 0.0f && s.seq != seq0, "L_z0 was reset with it (or the next apply overwrites the reset)");
    TEST_CHECK(g_ev_count[EVENT_CODE_FIRING_WITNESS_LEARN] == 1 && strcmp(g_ev_last_note[EVENT_CODE_FIRING_WITNESS_LEARN], "z1 reset") == 0, "logged as reset");
    TEST_CHECK(post("action=learn_undo&zone=1") == 200, "the reset can be undone (one level)");
    TEST_CHECK(g_store_n[1] == 3 && fabsf(g_store_l[1] - 6.0f) < 1e-4f, "undo restores the value before the reset");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(fabsf(s.z[1].lz0 - 6.0f) < 1e-4f, "L_z0 follows the undo");
    TEST_CHECK(post("action=learn_undo&zone=1") == 409, "only one level");
    g_store_fail = true;
    TEST_CHECK(post("action=reset_learned&zone=all") == 200 && body_has("\"saved\":false"), "a failed write is saved:false, the RAM value stands");
    g_store_fail = false;
    // WP8b M3: a failed write still changed the RAM table, so L_z0 must follow it
    g_store_l[1] = 4.0f;
    g_store_n[1] = 2;
    (void)profile_executor_witness_set_lz0(1, 4.0);
    g_store_fail = true;
    TEST_CHECK(post("action=reset_learned&zone=1") == 200 && body_has("\"saved\":false"), "a failed reset write is saved:false");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(s.z[1].lz0 == 0.0f, "L_z0 follows the RAM reset even though the write failed");
    g_store_fail = false;
    // WP8b LOW-5: a failed write with ram_changed false (the table already held the value) still moves L_z0
    g_store_l[1] = 4.0f;
    g_store_n[1] = 2;
    (void)profile_executor_witness_set_lz0(1, 4.0);
    g_store_fail = true;
    g_store_fail_unchanged = true;
    TEST_CHECK(post("action=reset_learned&zone=1") == 200 && body_has("\"saved\":false"), "a failed write on an unchanged table is saved:false");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(s.z[1].lz0 == 0.0f, "LOW-5: L_z0 still follows (the store did not refuse before its lock)");
    g_store_fail_unchanged = false;
    g_store_fail = false;
    g_run = false;
    TEST_CHECK(post("action=reset_learned&zone=2") == 200, "reset_learned works between firings (store only)");
}

static void test_saved_false_on_apply(void)
{
    TEST_SECTION("apply: a failed learned-offset write answers saved:false but the correction stands");
    reset_world(600);
    do_setup("0,1,2");
    char b[400];
    const unsigned seq0 = cur_seq();
    const char *obs = "0:3,2,0;1:3,2,0;2:3,2,0";
    body_look(b, sizeof(b), "preview", obs, seq0, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "preview");
    const int nd = (int)jint("\"dwell_new_min\":");
    g_store_fail = true;
    body_look(b, sizeof(b), "apply", obs, seq0, WITNESS_PLAN_HOLD, nd, "0,0,0", (unsigned long)live_profile_generation());
    TEST_CHECK(post(b) == 200 && body_has("\"saved\":false"), "saved:false");
    TEST_CHECK(g_rec.z[1].observed, "the look is committed regardless");
}

// start of the peak, not dwelling, every zone's cones 25 C behind its thermocouple estimate (lower heat work), learned offsets on file
static void ls_world(void)
{
    reset_world(0);
    g_in.dwelling = false;
    g_in.segment_elapsed_s = 0.0f;
    for (int z = 0; z < 3; z++) {
        build_hw(&g_hw[z], -25.0, 0);
        g_store_l[z] = 25.0f; // positive dT: lengthen, the need is above the 45 min cap
        g_store_n[z] = 3;
    }
}

static int ls_post(const char *action, int plan_kind, int dwell, const char *trims, unsigned seq, unsigned long gen)
{
    char b[300];
    if (plan_kind < 0 && !strcmp(action, "preview"))
        snprintf(b, sizeof(b), "action=preview&learned_start=1&seq=%u", seq);
    else
        snprintf(b, sizeof(b), "action=%s&learned_start=1&seq=%u&gen=%lu&expect_dwell_min=%d&expect_trims=%s&plan=%s", action, seq, gen, dwell, trims,
                 plan_kind == WITNESS_PLAN_HOLD ? "hold" : "trim_hold");
    return post(b);
}

/* The status-poll side of the learned-start offer: the hook the route registers into GET /api/profile_exec's witness object. */
static int g_extra_observed_override = -1; /* >= 0: the observed mask the status poll reports (WP10b: the "uncorrected" mark) */
static void extra_for(const witness_rec_snap_t *s, char *out, size_t cap)
{
    profile_exec_status_t *st = calloc(1, sizeof(*st));
    st->witness_placed_mask = (uint8_t)((s->z[0].placed ? 1 : 0) | (s->z[1].placed ? 2 : 0) | (s->z[2].placed ? 4 : 0));
    st->witness_observed_mask = (uint8_t)((s->z[0].observed ? 1 : 0) | (s->z[1].observed ? 2 : 0) | (s->z[2].observed ? 4 : 0));
    if (g_extra_observed_override >= 0) st->witness_observed_mask = (uint8_t)g_extra_observed_override;
    st->state = PROFILE_EXEC_RUNNING;
    st->witness_seq = s->seq;
    st->witness_seg = s->witness_seg;
    st->witness_pre_done = s->pre_done;
    st->witness_hot_start = s->hot_start;
    st->witness_cones_frozen = s->cones_frozen;
    st->segment_index = (uint8_t)g_in.segment_index;
    st->dwelling = g_in.dwelling;
    out[0] = '\0';
    if (g_extra_fn) g_extra_fn(out, cap, 0, st);
    free(st);
}

static void test_hot_start_anchoring(void)
{
    TEST_SECTION("WP10: a hot start is anchored through the real route: preview changes nothing, apply anchors once, the next look is an ordinary look");
    char b[400];
    reset_world(0);
    witness_rec_reset(&g_rec, true, 7);
    witness_rec_set_origin_peak(&g_rec, DWELL0, PEAK_C);
    g_in.dwelling = false;
    for (int z = 0; z < 3; z++) {
        g_in.z[z].mean_c = 1000.0f;
        build_hw(&g_hw[z], 0.0, 0);
    }
    do_setup("0,1,2");
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(s.hot_start && !s.z[1].anchored, "a hot start leaves the set unanchored");
    unsigned seq = cur_seq();
    const int events0 = g_ev_count[EVENT_CODE_FIRING_WITNESS];
    body_look(b, sizeof(b), "preview", "1:3,0,0", seq, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200 && body_has("\"anchoring\":true") && body_has("\"status\":\"preview\""), "preview: answered as an anchoring preview");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(!s.z[1].anchored && cur_seq() == seq && g_ev_count[EVENT_CODE_FIRING_WITNESS] == events0 && working_dwell() == -1, "preview: nothing anchored, no seq bump, no event, no edit");
    body_look(b, sizeof(b), "apply", "1:3,0,0", seq, WITNESS_PLAN_HOLD, DWELL0, "0,0,0", (unsigned long)live_profile_generation());
    TEST_CHECK(post(b) == 200 && body_has("\"status\":\"anchored\""), "apply: the zone is anchored");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(s.z[1].anchored && !s.z[0].anchored && g_ev_count[EVENT_CODE_FIRING_WITNESS] == events0 + 1, "apply: only that zone is anchored and one event is logged");
    TEST_CHECK(working_dwell() == -1 && nothing_pending(), "apply: anchoring is record only, the schedule is untouched");
    body_look(b, sizeof(b), "preview", "1:3,0,0", cur_seq(), -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200 && body_has("\"anchoring\":false") && !body_has("\"status\":\"anchored\""), "once the set is anchored the next look is an ordinary look, not another anchoring");
    TEST_CHECK(g_ev_count[EVENT_CODE_FIRING_WITNESS] == events0 + 1, "and that preview logs nothing");
}

/* WP10b: parse `"<key>":["a","b","c"]` into three labels; false when the key is absent or not a 3-label array. */
static bool wp10b_labels(const char *text, const char *key, char out[3][12])
{
    const char *p = strstr(text, key);
    if (!p) return false;
    p += strlen(key);
    for (int k = 0; k < 3; k++) {
        if (*p != '"') return false;
        p++;
        int n = 0;
        while (*p && *p != '"' && n < 11) out[k][n++] = *p++;
        out[k][n] = '\0';
        if (*p != '"') return false;
        p++;
        if (k < 2) {
            if (*p != ',') return false;
            p++;
        }
    }
    return *p == ']';
}

static bool edit_working(int seg, float target_c, int dwell_min);
static void test_cone_set_pre_equals_setup(void)
{
    TEST_SECTION("WP10b HIGH-1: the status poll carries the cone set setup would freeze (cone_set_pre), the same function, never a literal");
    dashboard_json_set_witness_extra(wit_witness_extra);
    reset_world(300);
    wit_cache_invalidate();
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    char out[400];
    char pre[3][12], got[3][12], snaplb[3][12];
    extra_for(&s, out, sizeof(out));
    if (getenv("WP9_VERBOSE")) printf("    [pre] %s\n", out);
    TEST_CHECK(!s.setup && wp10b_labels(out, "\"cone_set_pre\":[", pre), "before setup the poll carries cone_set_pre as three labels");
    TEST_CHECK(strstr(out, "\"cone_set_pre_reason\"") == NULL, "and no reason when the set is known");
    TEST_CHECK(s_pre != NULL && s_pre->valid && s_pre->run_key == profile_executor_run_key(), "the answer is cached per run (PSRAM pointer, not a static array)");
    char out2[400];
    extra_for(&s, out2, sizeof(out2));
    TEST_CHECK(strcmp(out, out2) == 0, "a second poll answers the same (cached)");
    do_setup("0,1,2");
    TEST_CHECK(wp10b_labels(s_resp_body, "\"cone_labels\":[", got), "the setup answer carries the labels of the frozen set");
    profile_executor_witness_snapshot(&s);
    for (int k = 0; k < 3; k++) snprintf(snaplb[k], sizeof(snaplb[k]), "%s", cone_table_get(s.cone_set[k])->cone_label);
    TEST_CHECK(!strcmp(pre[0], got[0]) && !strcmp(pre[1], got[1]) && !strcmp(pre[2], got[2]), "cone_set_pre BEFORE setup equals the set the setup answer reports");
    TEST_CHECK(!strcmp(pre[0], snaplb[0]) && !strcmp(pre[1], snaplb[1]) && !strcmp(pre[2], snaplb[2]), "and the set the record froze");
    extra_for(&s, out, sizeof(out));
    if (getenv("WP9_VERBOSE")) printf("    [pre] %s\n", out);
    char after[3][12];
    TEST_CHECK(wp10b_labels(out, "\"cone_set_pre\":[", after) && !strcmp(after[1], pre[1]), "after setup (Change sets) the poll still carries the current forecast set");
    /* a Change sets after the firing gained minutes keeps the set (H1) and so does the poll */
    int d1 = 0;
    TEST_CHECK(cap_look("3,0,0", &d1) == 200 && d1 > DWELL0, "a lengthening look went through");
    profile_executor_witness_snapshot(&s);
    wit_cache_invalidate();
    extra_for(&s, out, sizeof(out));
    if (getenv("WP9_VERBOSE")) printf("    [pre] %s\n", out);
    TEST_CHECK(wp10b_labels(out, "\"cone_set_pre\":[", after) && !strcmp(after[0], pre[0]) && !strcmp(after[1], pre[1]) && !strcmp(after[2], pre[2]),
               "the poll after the hold grew still names the origin schedule's set");
    /* a peak that fits no cone set: the reason, never a literal set; setup refuses with the same reason */
    reset_world(300);
    g_hard_ceiling_c = 2000.0f;
    wit_cache_invalidate();
    profile_executor_witness_snapshot(&s);
    extra_for(&s, out, sizeof(out)); /* fills the cache with the usable set of the unedited schedule */
    TEST_CHECK(strstr(out, "\"cone_set_pre\":[") != NULL && s_pre->valid, "(the unedited schedule's set is cached)");
    TEST_CHECK(edit_working(PEAK_SEG, 1700.0f, -1), "(the schedule's peak is edited to 1700 C)");
    /* no wit_cache_invalidate() here: the live generation in the cache key must invalidate the cached set by itself */
    profile_executor_witness_snapshot(&s);
    extra_for(&s, out, sizeof(out));
    if (getenv("WP9_VERBOSE")) printf("    [pre] %s\n", out);
    TEST_CHECK(strstr(out, "\"cone_set_pre\":null,\"cone_set_pre_reason\":\"cone_range\",") != NULL, "a peak outside the cone chart: cone_set_pre null with reason cone_range");
    TEST_CHECK(post("action=setup&zones=0") == 409 && body_has("cone_range"), "and setup refuses it with the same reason");
    /* WP10b: setup states the set the user ticked (expect_cones); a different forecast set is refused 409 with the new labels, nothing frozen */
    reset_world(300);
    wit_cache_invalidate();
    TEST_CHECK(post("action=setup&zones=0,1,2&control=all&expect_cones=1,2,3") == 409 && body_has("\"error_code\":\"cone_set_changed\"") && body_has("\"cone_labels\":[\"6\",\"7\",\"8\"]"),
               "setup with a stale expect_cones answers 409 cone_set_changed with the current labels");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(!s.setup && !s.cones_frozen, "and froze nothing");
    TEST_CHECK(post("action=setup&zones=0,1,2&control=all") == 400 && body_has("expect_cones is required"), "setup without expect_cones is a 400 (a cached old page cannot skip the check)");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(!s.setup && !s.cones_frozen, "and froze nothing");
    TEST_CHECK(post("action=setup&zones=0,1,2&control=all&expect_cones=6,7,8") == 200, "the matching expect_cones is accepted");
    reset_world(300);
    wit_cache_invalidate();
    profile_executor_witness_snapshot(&s);
    /* the peak is over: setup refuses past_peak, so the poll says so */
    reset_world(300);
    wit_cache_invalidate();
    profile_executor_witness_snapshot(&s);
    g_in.segment_index = PEAK_SEG + 1;
    extra_for(&s, out, sizeof(out));
    if (getenv("WP9_VERBOSE")) printf("    [pre] %s\n", out);
    TEST_CHECK(strstr(out, "\"cone_set_pre\":null,\"cone_set_pre_reason\":\"past_peak\",") != NULL, "past the peak: reason past_peak");
    g_in.segment_index = PEAK_SEG;
    /* no run: not_running, nothing cached */
    reset_world(300);
    wit_cache_invalidate();
    g_snapshot_ok = false;
    extra_for(&s, out, sizeof(out));
    if (getenv("WP9_VERBOSE")) printf("    [pre] %s\n", out);
    TEST_CHECK(strstr(out, "\"cone_set_pre_reason\":\"not_running\",") != NULL && !s_pre->valid, "no readable run: reason not_running, not cached");
    g_snapshot_ok = true;
    /* any route action drops the cached set */
    extra_for(&s, out, sizeof(out));
    if (getenv("WP9_VERBOSE")) printf("    [pre] %s\n", out);
    TEST_CHECK(s_pre->valid, "a poll fills the cache");
    wit_cache_invalidate();
    TEST_CHECK(!s_pre->valid, "wit_cache_invalidate() drops it (every route action does)");
    /* a route action holds the lock: busy, never a guess */
    g_test_stub_semaphore_fail_nth = 1; /* the poll's own non-blocking take fails, as it does while a route action holds the lock */
    extra_for(&s, out, sizeof(out));
    if (getenv("WP9_VERBOSE")) printf("    [pre] %s\n", out);
    g_test_stub_semaphore_fail_nth = 0;
    TEST_CHECK(strstr(out, "\"cone_set_pre\":null,\"cone_set_pre_reason\":\"busy\",") != NULL, "while a route action runs the poll says busy");
}

static void test_wp10b_preview_trims_and_uncorrected(void)
{
    TEST_SECTION("WP10b LOW-3 / LOW-4: the preview carries the working copy's trims; a looked-at zone's prediction is marked uncorrected");
    reset_world(300);
    do_setup("0,1,2");
    char b[400];
    body_look(b, sizeof(b), "preview", "0:3,0,0;1:3,0,0;2:3,0,0", cur_seq(), -1, 0, "0,0,0", 0);
    const int pst = post(b);
    print_if_verbose("preview");
    TEST_CHECK(pst == 200 && body_has("\"trims_cur_c\":[0"), "preview answers trims_cur_c (a record-only apply sends these as expect_trims)");
    dashboard_json_set_witness_extra(wit_witness_extra);
    ls_world();
    do_setup("0,1,2");
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    char out[600];
    g_extra_observed_override = 2; /* zone 1 has been looked at */
    wit_cache_invalidate();
    extra_for(&s, out, sizeof(out));
    if (getenv("WP9_VERBOSE")) printf("    [pre] %s\n", out);
    g_extra_observed_override = -1;
    const char *p1 = strstr(out, "{\"zone\":1,\"cones\":[");
    const char *p0 = strstr(out, "{\"zone\":0,\"cones\":[");
    TEST_CHECK(p1 && p0 && strstr(p1, "\"uncorrected\":true}") != NULL && strstr(p1, "\"uncorrected\":true}") < strstr(p1, "{\"zone\":2"), "the observed zone's prediction is marked uncorrected");
    TEST_CHECK(p0 && strstr(p0, "\"uncorrected\":true}") > strstr(p0, "{\"zone\":1"), "a zone that was not looked at is not");
}

static void test_learned_start_in_get_status(void)
{
    TEST_SECTION("WP10 review: the learned-start offer is read from the status poll's witness object, which writes nothing");
    dashboard_json_set_witness_extra(wit_witness_extra); /* what profiles_live_witness_http_register() does (pinned in test_source_pins) */
    TEST_CHECK(g_extra_fn != NULL, "the hook is installed");
    ls_world();
    do_setup("0,1,2");
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    {
        char pr[600];
        extra_for(&s, pr, sizeof(pr));
        const char *p = strstr(pr, "\"pred\":[{\"zone\":0,\"cones\":[[");
        TEST_CHECK(p != NULL && strstr(p, "{\"zone\":1,\"cones\":[[") != NULL && strstr(p, "{\"zone\":2,\"cones\":[[") != NULL && strstr(p, "],") != NULL,
                   "each placed zone carries the predicted [state,bend] of its three cones");
        TEST_CHECK(strstr(pr, "\"learned_start\"") != NULL && strstr(pr, "\"learned_start\"") < p, "the prediction follows the learned-start part and the object stays well formed");
    }
    const unsigned seq0 = s.seq;
    const int events0 = g_ev_count[EVENT_CODE_FIRING_WITNESS];
    char out[400];
    extra_for(&s, out, sizeof(out));
    TEST_CHECK(strstr(out, "\"run\":\"31864771072\",") != NULL, "the run identity is in the object");
    TEST_CHECK(strstr(out, "\"learned_start\":{\"available\":true,\"dwell_new_min\":65,\"plan\":\"hold\",\"trims_c\":[0.00,0.00,0.00]},") != NULL,
               "the GET object carries the learned-start offer (65 min, the 45 min cap)");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(s.seq == seq0 && !s.pre_done && s.added_min == 0 && working_dwell() == -1 && nothing_pending() && g_ev_count[EVENT_CODE_FIRING_WITNESS] == events0,
               "reading it changed nothing: no seq bump, no token, no live edit, no event");
    char out2[400];
    extra_for(&s, out2, sizeof(out2));
    TEST_CHECK(strcmp(out, out2) == 0, "a second poll answers the same (cached)");
    const unsigned long gen = (unsigned long)live_profile_generation();
    TEST_CHECK(ls_post("apply", WITNESS_PLAN_HOLD, 65, "0,0,0", seq0, gen) == 200, "setup: the confirmed apply goes through");
    profile_executor_witness_snapshot(&s);
    extra_for(&s, out, sizeof(out));
    TEST_CHECK(strstr(out, "\"learned_start\":{\"available\":false},") != NULL, "once the learned start is spent the offer is gone (the plain unavailable form)");
    ls_world();
    do_setup("0,1,2");
    profile_executor_witness_snapshot(&s);
    extra_for(&s, out, sizeof(out));
    TEST_CHECK(strstr(out, "\"available\":true") != NULL, "a new firing offers it again (the cache does not outlive the route actions)");

    // the cache: PSRAM (a pointer, not a static array), keyed on the profile-store epoch and the run, and filled only after a successful load
    TEST_CHECK(s_cache != NULL && s_cache->valid && s_cache->epoch == live_profile_change_epoch() && s_cache->run_key == profile_executor_run_key(), "a poll fills the cache with its key");
    TEST_CHECK(ls_post("preview", -1, 0, "", cur_seq(), 0) == 200 && !s_cache->valid, "any route action drops the cached entry (wit_cache_invalidate() from the dispatcher)");
    extra_for(&s, out, sizeof(out));
    TEST_CHECK(s_cache->valid, "setup: the poll after the action refills it");
    live_profile_note_change();
    TEST_CHECK(s_cache->epoch != live_profile_change_epoch(), "a profile delete (epoch bump) makes the cached entry stale");
    extra_for(&s, out, sizeof(out));
    TEST_CHECK(s_cache->valid && s_cache->epoch == live_profile_change_epoch(), "and the next poll recomputes it");
    wit_cache_invalidate();
    TEST_CHECK(!s_cache->valid, "wit_cache_invalidate() drops it");
    s_cache->t_ms = 12345u;
    g_snapshot_ok = false; /* no readable record: the offer is the plain unavailable form and nothing is cached */
    extra_for(&s, out, sizeof(out));
    g_snapshot_ok = true;
    TEST_CHECK(!s_cache->valid && strstr(out, "\"learned_start\":{\"available\":false},") != NULL, "a failed load is answered plainly and never cached");
}

static void test_learned_start(void)
{
    TEST_SECTION("learned start (decision 62, sec 7.1): proposed by setup, applied only when confirmed, once per firing");
    ls_world();
    do_setup("0,1,2");
    print_if_verbose("ls setup");
    TEST_CHECK(body_has("\"learned_start\":{\"available\":true,\"dwell_new_min\":65"), "setup proposes the learned start (65 min: the 45 min cap)");
    TEST_CHECK(working_dwell() == -1 && nothing_pending(), "setup applies nothing without a confirmation");
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(!s.pre_done && s.added_min == 0, "and takes no token");
    unsigned seq = cur_seq();
    TEST_CHECK(ls_post("preview", -1, 0, "", seq, 0) == 200 && body_has("\"dwell_new_min\":65") && working_dwell() == -1, "a preview shows it and changes nothing");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(!s.pre_done && cur_seq() == seq, "a preview takes no token and does not move the record");
    const unsigned long gen = (unsigned long)live_profile_generation();
    TEST_CHECK(ls_post("apply", WITNESS_PLAN_HOLD, 60, "0,0,0", seq, gen) == 409 && body_has("\"error_code\":\"stale\""), "a wrong expect_dwell_min is stale");
    TEST_CHECK(ls_post("apply", WITNESS_PLAN_HOLD, 65, "0,0,0", seq + 1, gen) == 409, "a wrong seq is stale");
    TEST_CHECK(ls_post("apply", WITNESS_PLAN_HOLD, 65, "0,0,0", seq, gen + 1) == 409 && body_has("working copy changed elsewhere"), "a wrong gen is stale");
    TEST_CHECK(working_dwell() == -1 && nothing_pending(), "nothing changed by the refusals");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(!s.pre_done, "and no token was spent");
    // a HARD refusal leaves the token for a retry
    g_hard_ceiling_c = 1000.0f;
    TEST_CHECK(ls_post("apply", WITNESS_PLAN_HOLD, 65, "0,0,0", seq, gen) == 409 && body_has("\"error_code\":\"core\""), "the core refuses (HARD)");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(nothing_pending() && !s.pre_done && s.added_min == 0, "nothing pending, no token spent, no minutes counted");
    g_hard_ceiling_c = 1300.0f;
    const int ev0 = g_ev_count[EVENT_CODE_FIRING_WITNESS];
    TEST_CHECK(ls_post("apply", WITNESS_PLAN_HOLD, 65, "0,0,0", seq, gen) == 200 && body_has("\"applied\":true"), "the confirmed apply goes through");
    print_if_verbose("ls apply");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(working_dwell() == DWELL0 + WITNESS_ADD_MAX_MIN && s.added_min == WITNESS_ADD_MAX_MIN, "+45 min (the cap), counted against the firing headroom");
    TEST_CHECK(s.pre_done && !s.z[0].observed && !s.z[1].observed && !s.z[2].observed, "the token is spent; no zone was observed");
    TEST_CHECK(g_ev_count[EVENT_CODE_FIRING_WITNESS] == ev0 + 1 && strcmp(g_ev_last_note[EVENT_CODE_FIRING_WITNESS], "learned start") == 0, "a code-7 event names the learned start");
    // one-shot: a replay with fresh seq / gen / expectations is refused
    seq = cur_seq();
    TEST_CHECK(ls_post("apply", WITNESS_PLAN_HOLD, 65, "0,0,0", seq, (unsigned long)live_profile_generation()) == 409 &&
                   body_has("learned_start_unavailable"),
               "a second confirmed apply is refused: one learned start per firing");
    TEST_CHECK(working_dwell() == DWELL0 + WITNESS_ADD_MAX_MIN, "nothing moved");
    do_setup("0,1,2");
    TEST_CHECK(body_has("\"learned_start\":{\"available\":false"), "a re-setup does not offer it again");
    // N1: the token does not leak into the next solve (decision 62: the learned start is one solve, never a later look's)
    TEST_CHECK(!g_rec.learned_token && g_rec.pre_done, "the confirmed apply leaves no one-shot token behind");
    seq = cur_seq();
    char bn[400];
    body_look(bn, sizeof(bn), "preview", "1:3,2,0", seq, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(bn) == 200 && !g_rec.learned_token, "a later look's solve does not carry the learned start");

    // a committed look, then the zones unplaced: still refused (the run-level latch)
    ls_world();
    do_setup("0,1,2");
    seq = cur_seq();
    char b[400];
    body_look(b, sizeof(b), "preview", "1:3,2,0", seq, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "a look preview at the peak start");
    print_if_verbose("ls look preview");
    const int nd = (int)jint("\"dwell_new_min\":");
    body_look(b, sizeof(b), "apply", "1:3,2,0", seq, WITNESS_PLAN_HOLD, nd, "0,0,0", (unsigned long)live_profile_generation());
    const int st = post(b);
    print_if_verbose("ls look apply");
    TEST_CHECK(st == 200, "the look is committed");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(s.look_committed, "the record latches that a look was committed");
    do_setup("0"); // zone 1 and 2 unplaced
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(!s.z[1].placed && !s.z[1].observed && s.look_committed, "unplacing a zone clears its observation but not the run-level latch");
    seq = cur_seq();
    TEST_CHECK(ls_post("preview", -1, 0, "", seq, 0) == 409 && body_has("learned_start_unavailable"), "the learned start is refused after a committed look");
    TEST_CHECK(body_has("\"learned_start\":{\"available\":false") == 0, "(the refusal is an error body)");

    // while dwelling: never offered
    ls_world();
    g_in.dwelling = true;
    do_setup("0,1,2");
    TEST_CHECK(body_has("\"learned_start\":{\"available\":false") && working_dwell() == -1, "not offered while dwelling");
    // no learned offsets: not offered
    ls_world();
    for (int z = 0; z < 3; z++) g_store_n[z] = 0;
    do_setup("0,1,2");
    TEST_CHECK(body_has("\"learned_start\":{\"available\":false"), "not offered without a learned offset");
}


// Direct unit test of wit_apply_prepare with a FORGED solve output: the route's own caps and the candidate diff check, whatever the solve said.
static bool forged_prepare(wit_work_t *w, int new_dwell, bool trim_plan, double t0, bool z0_ahead, bool *refused_diff)
{
    memset(w, 0, sizeof(*w));
    w->working = g_base;
    w->wseg = PEAK_SEG;
    w->dwell_old = DWELL0;
    w->peak_target_c = PEAK_C;
    w->in.segment_index = PEAK_SEG;
    w->in.dwelling = true;
    w->in.segment_elapsed_s = 300.0f;
    w->in.cross_zone_max_delta_c = 50.0f;
    w->snap.headroom_min = 120;
    for (int z = 0; z < 3; z++) {
        witness_trim_zone_t *tz = &w->tz[z];
        tz->eligible = tz->heating = true;
        tz->duty = 0.5f;
        tz->max_temp_c = 1300.0f;
        tz->target_c = PEAK_C;
        tz->mean_c = PEAK_C;
    }
    w->tz[0].ahead = z0_ahead;
    w->tz[0].step_c = 25.0f; // a flagged zone may step up to 25 C ... unless it is AHEAD at this look
    witness_plan_t *p = trim_plan ? &w->to.trim_hold : &w->to.hold;
    w->to.ok = true;
    w->to.recommended = trim_plan ? WITNESS_PLAN_TRIM_HOLD : WITNESS_PLAN_HOLD;
    p->valid = true;
    p->hold.ok = true;
    p->hold.new_dwell_min = new_dwell;
    p->hold.changed = new_dwell != DWELL0;
    p->hold.action = new_dwell > DWELL0 ? WITNESS_ACT_LENGTHEN : WITNESS_ACT_SHORTEN;
    p->trims_changed = trim_plan;
    for (int z = 0; z < 3; z++) p->new_trim_c[z] = 0.0;
    p->new_trim_c[0] = t0;
    w->plan_req = (int)w->to.recommended;
    w->expect_dwell = new_dwell;
    w->expect_trim[0] = (float)t0;
    const bool ok = wit_apply_prepare(w);
    *refused_diff = !ok && w->err_code && strcmp(w->err_code, "diff") == 0;
    return ok;
}

static void test_prepare_forged(void)
{
    TEST_SECTION("wit_apply_prepare: a forged solve output is refused 409 diff (caps, AHEAD) whatever the solve said");
    reset_world(600);
    wit_work_t *w = calloc(1, sizeof(*w));
    bool diff = false;
    TEST_CHECK(forged_prepare(w, DWELL0 + 20, false, 0.0, false, &diff) && w->changed, "control: +20 min passes the checks");
    TEST_CHECK(forged_prepare(w, DWELL0 + WITNESS_ADD_MAX_MIN, false, 0.0, false, &diff), "control: +45 min (the cap) passes");
    TEST_CHECK(!forged_prepare(w, DWELL0 + WITNESS_ADD_MAX_MIN + 1, false, 0.0, false, &diff) && diff, "+46 min is refused (one correction adds at most 45)");
    TEST_CHECK(!forged_prepare(w, DWELL0 + WITNESS_CORR_MAX_MIN + 1, false, 0.0, false, &diff) && diff, "+61 min is refused");
    w->snap.headroom_min = 0;
    {
        bool d2 = false;
        wit_work_t *w2 = calloc(1, sizeof(*w2));
        (void)forged_prepare(w2, DWELL0, false, 0.0, false, &d2); // fill the template
        w2->snap.headroom_min = 10;
        w2->dwell_new = 0;
        w2->to.hold.hold.new_dwell_min = DWELL0 + 20;
        w2->to.hold.hold.changed = true;
        w2->expect_dwell = DWELL0 + 20;
        w2->plan_req = WITNESS_PLAN_HOLD;
        w2->to.recommended = WITNESS_PLAN_HOLD;
        TEST_CHECK(!wit_apply_prepare(w2) && w2->err_code && strcmp(w2->err_code, "diff") == 0, "more than the firing's remaining headroom is refused");
        free(w2);
    }
    TEST_CHECK(forged_prepare(w, DWELL0, true, 20.0, false, &diff), "control: a 20 C raise on a flagged zone that is not AHEAD passes");
    TEST_CHECK(!forged_prepare(w, DWELL0, true, 20.0, true, &diff) && diff, "the same raise on an AHEAD-flagged zone is refused (decision 68: no flag step for an AHEAD raise)");
    free(w);
}

static double jdbl(const char *key)
{
    const char *p = strstr(s_resp_body, key);
    return p ? strtod(p + strlen(key), NULL) : -99999.0;
}

static void test_review_low_items(void)
{
    TEST_SECTION("L1 headroom after a refused commit; L2 seq; L3 tc_run; L4 error text; L5 exact learn target");
    char b[400];
    // ---- L1: the live edit is in, the record's commit is refused: the minutes are still counted ----
    reset_world(300);
    do_setup("0,1,2");
    unsigned seq = cur_seq();
    body_look(b, sizeof(b), "preview", "0:3,0,0;1:3,0,0;2:3,0,0", seq, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "L1: preview");
    int nd = (int)jint("\"dwell_new_min\":");
    TEST_CHECK(nd > DWELL0, "L1: the look lengthens (precondition)");
    g_fail_commit = true;
    body_look(b, sizeof(b), "apply", "0:3,0,0;1:3,0,0;2:3,0,0", seq, WITNESS_PLAN_HOLD, nd, "0,0,0", (unsigned long)live_profile_generation());
    TEST_CHECK(post(b) == 409 && body_has("\"error_code\":\"stale\""), "L1: the refused commit is reported (409 stale)");
    g_fail_commit = false;
    witness_rec_snap_t s2;
    profile_executor_witness_snapshot(&s2);
    TEST_CHECK(working_dwell() == nd && s2.added_min == nd - DWELL0 && s2.net_min == nd - DWELL0, "L1: the edit is in the working copy AND the minutes are counted (never under-counted)");

    // ---- L2 / L3: the anchoring answer (hot start) ----
    reset_world(0);
    witness_rec_reset(&g_rec, true, 7);
    witness_rec_set_origin_peak(&g_rec, DWELL0, PEAK_C);
    g_in.dwelling = false;
    for (int z = 0; z < 3; z++) {
        g_in.z[z].mean_c = 1000.0f;
        build_hw(&g_hw[z], 0.0, 0);
    }
    do_setup("0,1,2");
    g_rec.tc_seen = true;
    g_rec.tc_run.reason[1] = WITNESS_TC_REASON_AHEAD;
    g_rec.tc_run.ahead_c[1] = 12.0f;
    seq = cur_seq();
    body_look(b, sizeof(b), "apply", "1:3,0,0", seq, WITNESS_PLAN_HOLD, DWELL0, "0,0,0", (unsigned long)live_profile_generation());
    TEST_CHECK(post(b) == 200 && body_has("\"status\":\"anchored\""), "L2: the anchoring apply anchored zone 1");
    TEST_CHECK(cur_seq() != seq && jint("\"seq\":") == (long)cur_seq(), "L2: the answer carries the seq AFTER the anchoring commit");
    TEST_CHECK(body_has("\"tc_run\":[{\"zone\":1,\"reason\":\"ahead\""), "L3: the anchoring answer carries the real run summary");

    // ---- L4: the core's text is escaped and cut on a character boundary ----
    reset_world(600);
    do_setup("0,1,2");
    seq = cur_seq();
    body_look(b, sizeof(b), "preview", "0:3,2,0;1:3,2,0;2:3,2,0", seq, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "L4: preview");
    nd = (int)jint("\"dwell_new_min\":");
    memset(g_validate_err, 'a', sizeof(g_validate_err));
    g_validate_err[sizeof(g_validate_err) - 1] = '\0';
    memcpy(g_validate_err, "x\"y\\z", 5);
    g_validate_err[94] = (char)0xC2; // a two-byte degree sign whose second byte falls beyond the 95 byte copy
    g_validate_err[95] = (char)0xB0;
    g_hard_ceiling_c = 1000.0f;
    body_look(b, sizeof(b), "apply", "0:3,2,0;1:3,2,0;2:3,2,0", seq, WITNESS_PLAN_HOLD, nd, "0,0,0", (unsigned long)live_profile_generation());
    TEST_CHECK(post(b) == 409 && body_has("\"error_code\":\"core\""), "L4: the core refuses with long text");
    TEST_CHECK(body_has("x\\\"y\\\\z"), "L4: the quote and the backslash are escaped");
    TEST_CHECK(strchr(s_resp_body, (char)0xC2) == NULL, "L4: the cut never leaves half of a multi-byte character");
    g_validate_err[0] = '\0';
    g_hard_ceiling_c = 1300.0f;

    // ---- L5: the preview shows the exact learning target of the later look ----
    reset_world(300);
    do_setup("1");
    body_look(b, sizeof(b), "preview", "1:1,0,0", cur_seq(), -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "L5: look 1 preview");
    nd = (int)jint("\"dwell_new_min\":");
    body_look(b, sizeof(b), "apply", "1:1,0,0", cur_seq(), WITNESS_PLAN_HOLD, nd, "0,0,0", (unsigned long)live_profile_generation());
    TEST_CHECK(post(b) == 200, "L5: look 1 applied");
    body_look(b, sizeof(b), "preview", "1:3,1,0", cur_seq(), -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "L5: look 2 preview");
    const double pv = jdbl("\"learn_to_c\":");
    nd = (int)jint("\"dwell_new_min\":");
    body_look(b, sizeof(b), "apply", "1:3,1,0", cur_seq(), WITNESS_PLAN_HOLD, nd, "0,0,0", (unsigned long)live_profile_generation());
    TEST_CHECK(post(b) == 200, "L5: look 2 applied");
    TEST_CHECK(fabs(pv - (double)g_store_l[1]) < 0.01 && fabs(pv - 2.25) < 0.01, "L5: the preview's learn_to_c is exactly what the apply stores (2.25)");
}

// An Edit firing: rewrite the working copy through the same core the route uses.
static bool edit_working(int seg, float target_c, int dwell_min)
{
    profile_t p;
    live_edit_ctx_t ctx;
    char err[160] = {0};
    if (!live_edit_load(&p, &ctx)) return false;
    if (seg >= (int)p.segment_count) { // a new hotter segment after the peak: the peak moves there
        p.segments[seg] = p.segments[seg - 1];
        p.segment_count = (uint8_t)(seg + 1);
    }
    if (target_c > 0.0f) p.segments[seg].target_c = target_c;
    if (dwell_min >= 0) p.segments[seg].dwell_min = (uint32_t)dwell_min;
    const bool ok = live_edit_apply(&p, &ctx, err, sizeof(err));
    if (!ok) printf("edit_working refused: %s\n", err);
    return ok;
}

static void test_review2_items(void)
{
    TEST_SECTION("second review: learned-start refusals (N2), origin hold after a resume (N3), store not ready (N4, N5)");
    // N2: peak moved by an Edit firing
    ls_world();
    do_setup("0,1,2");
    TEST_CHECK(edit_working(PEAK_SEG + 1, 1300.0f, -1), "an Edit firing adds a hotter segment: the peak moves");
    unsigned seq = cur_seq();
    TEST_CHECK(ls_post("preview", -1, 0, "", seq, 0) == 409 && body_has("peak_changed"), "N2: the learned-start preview refuses a moved peak");
    TEST_CHECK(ls_post("apply", WITNESS_PLAN_HOLD, 65, "0,0,0", seq, (unsigned long)live_profile_generation()) == 409 && body_has("peak_changed"),
               "N2: and so does the apply");
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(!s.pre_done && s.added_min == 0, "N2: no token spent, no minutes counted");
    // N2: faulted pinned zone
    ls_world();
    do_setup("0,1,2");
    char bp[96];
    snprintf(bp, sizeof(bp), "action=setup&zones=0,1,2&control=1&expect_cones=6,7,8");
    TEST_CHECK(post(bp) == 200, "setup pinned to zone 1");
    g_in.z[1].ok = false;
    seq = cur_seq();
    TEST_CHECK(ls_post("preview", -1, 0, "", seq, 0) == 409 && body_has("zone_invalid"), "N2: a faulted pinned zone refuses the learned-start preview");
    TEST_CHECK(ls_post("apply", WITNESS_PLAN_HOLD, 65, "0,0,0", seq, (unsigned long)live_profile_generation()) == 409 && body_has("zone_invalid"),
               "N2: and the apply");
    g_in.z[1].ok = true;
    // an unobserved pinned zone is the normal case at the start: not a refusal
    seq = cur_seq();
    TEST_CHECK(ls_post("preview", -1, 0, "", seq, 0) == 200, "N2: a healthy pinned, unobserved zone still previews");
    TEST_CHECK(ls_post("apply", WITNESS_PLAN_HOLD, 65, "0,0,0", seq, (unsigned long)live_profile_generation()) == 200 && body_has("\"applied\":true"),
               "N2: and the confirmed apply goes through (an unobserved pin is not a refusal at the start)");

    // N3: a resume whose working hold carries the previous run's added minutes
    reset_world(0);
    TEST_CHECK(edit_working(PEAK_SEG, -1.0f, 140), "the working copy holds 140 min (a resumed run)");
    do_setup("0,1,2");
    TEST_CHECK(body_has("\"cone_set\":[29,30,31]"), "N3: the first setup still gets the origin schedule's cone set");

    // N4 / N5: store not read yet
    reset_world(600);
    for (int z = 0; z < 3; z++) {
        g_store_l[z] = 5.0f;
        g_store_n[z] = 3;
    }
    g_store_ready = false;
    do_setup("0,1,2");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(!s.z[1].lz0_set, "N4: setup with an unread store leaves L_z0 unset");
    g_store_ready = true;
    char b[400];
    seq = cur_seq();
    body_look(b, sizeof(b), "preview", "0:3,2,0;1:3,2,0;2:3,2,0", seq, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "a look once the store is ready");
    profile_executor_witness_snapshot(&s);
    TEST_CHECK(s.z[1].lz0_set && fabsf(s.z[1].lz0 - 5.0f) < 1e-4f, "N4: L_z0 = l_cur is taken at the first look after the store is ready");
    // undo state is not saved while the store is not ready
    g_store_ready = false;
    TEST_CHECK(post("action=reset_learned&zone=1") == 200 && body_has("\"undo\":false"), "N4: reset_learned while not ready saves no undo");
    TEST_CHECK(post("action=learn_undo&zone=1") == 409 && body_has("no_undo"), "N4: so there is nothing to undo");
    // N5: the preview shows no step while not ready, an apply makes one start attempt and can recover
    reset_world(600);
    g_store_ready = false;
    do_setup("0,1,2");
    seq = cur_seq();
    body_look(b, sizeof(b), "preview", "0:3,2,0;1:3,2,0;2:3,2,0", seq, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200 && fabs(jdbl("\"learn_to_c\":") - jdbl("\"learn_from_c\":")) < 1e-9, "N5: the preview shows no learning step while the store is not ready");
    const int nd = (int)jint("\"dwell_new_min\":");
    g_store_recovers = true;
    g_store_start_tries = 0;
    body_look(b, sizeof(b), "apply", "0:3,2,0;1:3,2,0;2:3,2,0", seq, WITNESS_PLAN_HOLD, nd, "0,0,0", (unsigned long)live_profile_generation());
    TEST_CHECK(post(b) == 200 && g_store_start_tries == 1, "N5: the apply makes exactly one store start attempt");
    TEST_CHECK(g_store_ready && g_store_writes > 0 && body_has("\"saved\":true"), "N5: a store that recovered is learned into in the same apply");
}

static void test_followup_min_through_http(void)
{
    TEST_SECTION("decision 69: an accepted look that flags a zone BEHIND answers followup_min = 10; a preview and a healthy look answer 0");
    reset_world(900);
    // zone 0's thermocouple reads 25 C high: its cones are far behind its estimate
    build_hw(&g_hw[0], 25.0, 900);
    do_setup("0,1,2");
    char b[400];
    const unsigned seq = cur_seq();
    witness_rec_snap_t s;
    profile_executor_witness_snapshot(&s);
    heatwork_state_t truth;
    build_hw(&truth, 0.0, 900);
    int c[3];
    for (int k = 0; k < 3; k++) c[k] = (int)witness_state_from_f(truth.f[s.cone_set[k]]);
    char obs[80];
    snprintf(obs, sizeof(obs), "0:%d,%d,%d;1:%d,%d,%d;2:%d,%d,%d", c[0], c[1], c[2], c[0], c[1], c[2], c[0], c[1], c[2]);
    body_look(b, sizeof(b), "preview", obs, seq, -1, 0, "0,0,0", 0);
    TEST_CHECK(post(b) == 200, "preview with one high-reading zone");
    print_if_verbose("followup preview");
    TEST_CHECK(body_has("\"followup_min\":0"), "a preview never schedules a follow-up");
    TEST_CHECK(body_has("\"zone\":0,\"reason\":\"behind"), "zone 0 is flagged BEHIND (the scenario is not vacuous)");
    double t[3];
    TEST_CHECK(plan_trims(2, t), "trim_hold plan trims");
    char trims[60];
    snprintf(trims, sizeof(trims), "%.2f,%.2f,%.2f", t[0], t[1], t[2]);
    const char *p = strstr(s_resp_body, "\"plan\":\"trim_hold\"");
    const int pd = p ? (int)strtol(strstr(p, "\"dwell_new_min\":") + strlen("\"dwell_new_min\":"), NULL, 10) : DWELL0;
    body_look(b, sizeof(b), "apply", obs, seq, WITNESS_PLAN_TRIM_HOLD, pd, trims, (unsigned long)live_profile_generation());
    TEST_CHECK(post(b) == 200, "the apply is accepted");
    print_if_verbose("followup apply");
    TEST_CHECK(body_has("\"applied\":true") && body_has("\"followup_min\":10"), "the accepted look names the 10 min follow-up");
}

static void test_source_pins(void)
{
    TEST_SECTION("source pins: the route is registered, never calls the gate it need not, keeps the call order");
    char *path = test_resolve_from_here(__FILE__, "../drivers/http/profiles_live_witness_http.c");
    char *src = path ? test_read_whole_file(path) : NULL;
    TEST_CHECK(src != NULL, "route source readable");
    if (src) {
        const char *lk = strstr(src, "xSemaphoreTake(s_lock, 0) != pdTRUE) return wit_extra_put(json, cap, o, k_none);");
        const char *rd = strstr(src, "c != NULL && c->valid && c->seq == st->witness_seq");
        TEST_CHECK(lk && rd && lk < rd, "WP10: the status hook takes the route lock before it reads the cache");
        TEST_CHECK(strstr(src, "static wit_cache_t *s_cache;") != NULL && strstr(src, "c->valid = true; /* only after a successful load */") != NULL, "WP10: the cache is a PSRAM pointer and is marked valid only after a load");
        const char *fill = strstr(src, "profile_executor_witness_zone_input(z, requested, requested");
        const char *tcfill = strstr(src, "profile_executor_witness_tc_zone_fill(&w->o_ctl, z");
        const char *eval = strstr(src, "profile_executor_witness_tc_eval(w->infp, n_z");
        const char *oddp = strstr(src, "fc->odd_traj = tz->odd;");
        TEST_CHECK(oddp && tcfill && oddp > tcfill && oddp < strstr(src, "witness_solve_in_t *sv"), "decision 69: every forecast input takes odd_traj from tz->odd, after the tc fill");
        TEST_CHECK(fill && tcfill && eval && fill < tcfill, "call order: zone input, THEN tc fill (eval precedes both in the handler)");
        TEST_CHECK(strstr(src, "witness_candidate_diff_trims_ok(&w->working, &w->cand, w->wseg, elapsed_min, w->tz") != NULL,
                   "the diff check takes the solve's own tz[] (step_c, ahead)");
        TEST_CHECK(strstr(src, "dashboard_json_set_witness_extra(wit_witness_extra);") != NULL, "register() installs the witness object hook");
        TEST_CHECK(strstr(src, "profile_executor_witness_commit_look(") != NULL && strstr(src, "profile_executor_witness_tc_commit(") == NULL,
                   "one atomic commit_look, never a separate tc commit");
        const char *cl = strstr(src, "profile_executor_witness_commit_look(w->tc_token");
        TEST_CHECK(cl != NULL && strstr(cl, "profile_executor_witness_suspect_persist()") != NULL &&
                       strstr(cl, "profile_executor_witness_suspect_persist()") < strstr(cl, "if (!committed)"),
                   "decision 70: a committed look hands a new warn / gross bit to the store (flash hop) before the reply");
        TEST_CHECK(strstr(src, "w->refusal == WITNESS_REF_IMPLAUSIBLE") != NULL && strstr(src, "profile_executor_witness_note_implausible(w->infp") != NULL,
                   "decision 70: a refused IMPLAUSIBLE apply still notes the gross look");
    }
    free(src);
    free(path);
}

int main(void)
{
    hal_kv_init_partition("profiles_nvs");
    mount_fresh_cfg_scratch();
    g_test_stub_semaphore_take_default = pdTRUE;
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_storage);

    test_setup();
    test_preview_is_read_only();
    test_apply_lengthens_within_caps();
    test_stale_refusals();
    test_record_only_never_forks();
    test_hard_validation_refuses();
    test_firing_cap_through_http();
    test_ahead_rule_through_http();
    test_resetup_keeps_cone_set();
    test_store_not_ready();
    test_learn_undo_reset();
    test_saved_false_on_apply();
    test_learned_start();
    test_hot_start_anchoring();
    test_learned_start_in_get_status();
    test_cone_set_pre_equals_setup();
    test_wp10b_preview_trims_and_uncorrected();
    test_prepare_forged();
    test_review_low_items();
    test_review2_items();
    test_followup_min_through_http();
    test_source_pins();

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    return 0;
}
