// profiles_live_witness_http -- POST /api/profile/live/witness (docs/WITNESS_CONE_PLAN.md sec 5.2, WP9). See the header.
//
// Call order of one look (plan "WP9 call order"): infer per requested zone -> refusals -> tc eval (token) -> per zone witness_rec_zone_input, THEN the
// tc zone fill (it rewrites the zone input) -> solve_fill -> witness_trim_solve. A PREVIEW stops there and mutates nothing (the infer, eval, fill and
// solve are all read-only). An APPLY recomputes exactly the same way and then: stale checks (seq, gen, expect_dwell_min, expect_trims), the diff check
// with the SAME tz[] (step_c, ahead) as the solve, the live-edit core (only when something changes: a record-only apply never forks), then ONE
// profile_executor_witness_commit_look (checks the tc token and every zone token, all or nothing), the learning step and the event log.
// Why the core runs before the commit: the core is the only step that can legitimately refuse (HARD validation, window); a refused apply must leave
// the record untouched. The commit can then only fail when the run itself moved on (ended / restarted) between the two, which answers 409.
//
// Zones are addressed by position 0..WIT_NZ-1. Large structs live in one per-request heap block (wit_work_t, PSRAM), never on the 8 KB httpd stack.
// One route lock serialises the witness actions (the record, the undo table and the anchoring table are touched by this route only).
#include "profiles_live_witness_http.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "backup_restore_state.h"
#include "cfg_fs_refusal_http.h"
#include "cone_table.h"
#include "dashboard_json.h"
#include "event_log.h"
#include "http_auth_http.h"
#include "http_form.h"
#include "live_edit_apply.h"
#include "live_profile.h"
#include "profile_executor.h"
#include "profile_trims.h"
#include "profiles_http_internal.h"
#include "system_mode_gate_http.h"
#include "unit_pref.h"
#include "wifi_provision_http.h"
#include "witness_hotstart.h"
#include "witness_learn.h"
#include "witness_offsets_store.h"

static const char *TAG = "profiles_live_witness";

#define WIT_NZ ((int)PROFILE_TRIM_ZONES)
#define WIT_BODY_MAX 384
#define WIT_JSON_MAX 3600
#define WIT_ERR_ESC 600
#define WIT_SEG_MAX (PROFILE_MAX_SEGMENTS + 1)
#define WIT_LOCK_WAIT_MS 2000
#define WIT_FAST_RATE_C_HR 60.0f /* witness_fc_in_t::fast_rate_c_hr: over-predicts F, so the error is on the under-fire side */

_Static_assert(WITNESS_REC_ZONES >= PROFILE_TRIM_ZONES, "the record must hold every trim zone");
_Static_assert(WITNESS_TRIM_ZONES >= PROFILE_TRIM_ZONES, "the trim solve must hold every trim zone");
_Static_assert(WITNESS_SETS_MAX >= PROFILE_TRIM_ZONES, "the apply gate must hold every set");

/* ---- route-lifetime state (zero-initialised: .bss, nothing in .data) ------------------------------------------------------------------------ */

/* One-level learned-offset undo per zone, valid for the run it was taken in (run = the top byte of the record's zone token). */
typedef struct {
    bool valid;
    uint8_t run;
    float l;
    int n;
} wit_undo_t;
static wit_undo_t s_undo[WIT_NZ];

/* Hot-start anchoring adds per zone (the record keeps only t_x; F and S gained t_x minutes of missing history at the zone's mean AT THE ANCHORING
 * look, which a later look at a hotter mean must not redo). df/ds: the three cones of the zone's own set; gdf/gds: the guard cone of a zone
 * without an anchored set (largest anchored t_x, plan 3.6). run-tagged like the undo. */
typedef struct {
    bool valid, gvalid;
    uint8_t run;
    double df[WITNESS_SET_CONES], ds[WITNESS_SET_CONES];
    double gdf, gds;
} wit_anchor_t;
static wit_anchor_t s_anchor[WIT_NZ];

static StaticSemaphore_t s_lock_storage;
static SemaphoreHandle_t s_lock;

/* ---- per-request work block ----------------------------------------------------------------------------------------------------------------- */

typedef struct {
    char body[WIT_BODY_MAX];
    char json[WIT_JSON_MAX];
    size_t jlen;
    bool jover;
    /* error */
    int err_http;
    const char *err_code;
    char err_msg[96];
    char err_extra[128];
    /* request */
    uint8_t req_mask;
    witness_state_t st[WIT_NZ][WITNESS_SET_CONES];
    bool have_seq, have_gen, have_expect_dwell, have_expect_trims, learn_big;
    unsigned long seq, gen;
    int expect_dwell;
    float expect_trim[WIT_NZ];
    int plan_req; /* witness_plan_kind_t, -1 = none */
    /* state */
    witness_rec_snap_t snap;
    profile_exec_witness_in_t in;
    live_edit_ctx_t ctx;
    profile_t working, cand;
    int wseg, dwell_old;
    float peak_target_c;
    bool dwelling_peak;
    uint8_t run;
    bool have_run;
    uint16_t seq_out;
    double l_cur[WITNESS_REC_ZONES], lz0[WITNESS_REC_ZONES];
    int n_cur[WITNESS_REC_ZONES];
    double add_f[WIT_NZ][WITNESS_SET_CONES], add_s[WIT_NZ][WITNESS_SET_CONES];
    /* look */
    witness_cone_fit_t fit[WIT_NZ][WITNESS_SET_CONES];
    witness_inference_t inf[WIT_NZ];
    uint32_t ztok[WITNESS_REC_ZONES];
    const witness_inference_t *infp[WITNESS_REC_ZONES];
    witness_tc_out_t o_ctl, o_disp;
    uint32_t tc_token;
    witness_seg_t seg[WIT_SEG_MAX];
    int nseg, peak_idx;
    witness_fc_in_t fc[WIT_NZ];
    witness_zone_in_t zi[WIT_NZ];
    witness_trim_zone_t tz[WIT_NZ];
    witness_trim_in_t ti;
    witness_trim_out_t to;
    double zmean[WIT_NZ];
    witness_refusal_t refusal;
    int kind;                    /* chosen plan kind, -1 = record-only */
    const witness_plan_t *plan;  /* the chosen plan (NULL = record-only) */
    int dwell_new;
    float trim_new[WIT_NZ];
    bool changed;
    bool ls_mode;                /* learned_start=1: the one-shot learned-offset solve, no observation */
    bool force_ls;               /* the solve runs with learned_start set without taking the record's token */
    char esc[WIT_ERR_ESC];       /* escaped error text */
} wit_work_t;

/* ---- JSON + error helpers ------------------------------------------------------------------------------------------------------------------- */

static void wj(wit_work_t *w, const char *fmt, ...)
{
    if (w->jover || w->jlen >= sizeof(w->json) - 1) {
        w->jover = true;
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(w->json + w->jlen, sizeof(w->json) - w->jlen, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof(w->json) - w->jlen) {
        w->jover = true;
        w->json[sizeof(w->json) - 1] = '\0';
        return;
    }
    w->jlen += (size_t)n;
}

static void wj_c(wit_work_t *w, double v)
{
    if (isfinite(v)) wj(w, "%.2f", v);
    else wj(w, "null");
}

static bool wit_fail(wit_work_t *w, int http, const char *code, const char *msg)
{
    w->err_http = http;
    w->err_code = code;
    size_t n = strlen(msg);
    if (n >= sizeof(w->err_msg)) {
        n = sizeof(w->err_msg) - 1;
        while (n > 0 && ((unsigned char)msg[n] & 0xC0u) == 0x80u) n--; /* never cut a multi-byte character */
    }
    memcpy(w->err_msg, msg, n);
    w->err_msg[n] = '\0';
    return false;
}

static esp_err_t wit_send_err(httpd_req_t *req, wit_work_t *w)
{
    const char *status = w->err_http == 400 ? "400 Bad Request"
                         : w->err_http == 409 ? "409 Conflict"
                         : w->err_http == 503 ? "503 Service Unavailable"
                                              : "500 Internal Server Error";
    profiles_http_json_escape(w->err_msg, w->esc, sizeof(w->esc));
    int n = snprintf(w->json, sizeof(w->json), "{\"ok\":false,\"error\":\"%s\",\"error_code\":\"%s\"%s}", w->esc, w->err_code ? w->err_code : "error",
                     w->err_extra);
    if (n < 0 || (size_t)n >= sizeof(w->json)) n = (int)strlen(w->json);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, w->json, (size_t)n);
}

static esp_err_t wit_send_json(httpd_req_t *req, wit_work_t *w)
{
    if (w->jover) {
        wit_fail(w, 500, "overflow", "response did not fit");
        return wit_send_err(req, w);
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, w->json, w->jlen);
}

static const char *wit_unit(void)
{
    return unit_pref_suffix(unit_pref_get());
}

/* tc_suspect items (sec 7.2): data only, the page builds the sentence. */
static void wj_tc(wit_work_t *w, const char *key, const witness_tc_sum_t *s)
{
    static const char *const names[] = {"", "behind", "ahead", "behind_at_least", "learned_behind", "learned_ahead"};
    witness_tc_item_t it[WITNESS_REC_TC_ITEMS];
    const int n = witness_rec_tc_items(s, it, WITNESS_REC_TC_ITEMS);
    wj(w, ",\"%s\":[", key);
    for (int i = 0; i < n; i++) {
        const unsigned r = it[i].reason <= WITNESS_TC_ITEM_LEARNED_AHEAD ? it[i].reason : 0u;
        wj(w, "%s{\"zone\":%u,\"reason\":\"%s\",\"excess_c\":", i ? "," : "", (unsigned)it[i].zone, names[r]);
        wj_c(w, it[i].excess_c);
        wj(w, "}");
    }
    wj(w, "]");
    if (s->differ) {
        wj(w, ",\"%s_differ_c\":", key);
        wj_c(w, s->differ_c);
    }
}

/* ---- parsing -------------------------------------------------------------------------------------------------------------------------------- */

static bool wit_field(const wit_work_t *w, const char *key, char *out, size_t cap)
{
    return http_form_find_field(w->body, key, out, cap) >= 0;
}

static bool wit_parse_ulong(const char *s, unsigned long *out)
{
    if (s == NULL || s[0] < '0' || s[0] > '9') return false;
    char *endp = NULL;
    unsigned long v = strtoul(s, &endp, 10);
    if (endp == NULL || *endp != '\0') return false;
    *out = v;
    return true;
}

static bool wit_parse_float(const char *s, float *out)
{
    if (s == NULL || *s == '\0') return false;
    char *endp = NULL;
    double v = strtod(s, &endp);
    if (endp == NULL || *endp != '\0' || !isfinite(v)) return false;
    *out = (float)v;
    return true;
}

/* obs=<zone>:<g>,<f>,<u>[;...], every state 0..3, one entry per zone. */
static bool wit_parse_obs(wit_work_t *w, const char *s)
{
    const char *p = s;
    w->req_mask = 0;
    while (*p) {
        if (*p < '0' || *p >= '0' + WIT_NZ || p[1] != ':') return wit_fail(w, 400, "bad_obs", "obs: zone 0..2 then ':'");
        const int z = *p - '0';
        if (w->req_mask & (1u << z)) return wit_fail(w, 400, "bad_obs", "obs: a zone twice");
        p += 2;
        for (int k = 0; k < WITNESS_SET_CONES; k++) {
            if (*p < '0' || *p > '3') return wit_fail(w, 400, "bad_obs", "obs: state 0..3");
            w->st[z][k] = (witness_state_t)(*p - '0');
            p++;
            if (k < WITNESS_SET_CONES - 1) {
                if (*p != ',') return wit_fail(w, 400, "bad_obs", "obs: three states g,f,u");
                p++;
            }
        }
        w->req_mask |= (uint8_t)(1u << z);
        if (*p == ';') p++;
        else if (*p != '\0') return wit_fail(w, 400, "bad_obs", "obs: ';' between zones");
    }
    if (w->req_mask == 0) return wit_fail(w, 400, "no_obs", "choose the zone whose cones you looked at"); /* never default to zone 0 */
    return true;
}

static bool wit_parse_look_fields(wit_work_t *w, bool apply)
{
    char v[96];
    unsigned long u;
    w->ls_mode = false;
    if (wit_field(w, "learned_start", v, sizeof(v))) {
        if (strcmp(v, "1") == 0) w->ls_mode = true;
        else if (strcmp(v, "0") != 0) return wit_fail(w, 400, "bad_request", "learned_start: 0 or 1");
    }
    w->req_mask = 0;
    if (!w->ls_mode) {
        if (!wit_field(w, "obs", v, sizeof(v)) || v[0] == '\0') return wit_fail(w, 400, "no_obs", "choose the zone whose cones you looked at");
        if (!wit_parse_obs(w, v)) return false;
    }
    if (!wit_field(w, "seq", v, sizeof(v)) || !wit_parse_ulong(v, &w->seq) || w->seq > 0xFFFFul)
        return wit_fail(w, 400, "bad_request", "seq is required");
    w->have_seq = true;
    w->plan_req = -1;
    w->learn_big = false;
    if (!apply) return true;
    if (!wit_field(w, "gen", v, sizeof(v)) || !wit_parse_ulong(v, &w->gen)) return wit_fail(w, 400, "bad_request", "gen is required");
    w->have_gen = true;
    if (!wit_field(w, "expect_dwell_min", v, sizeof(v)) || !wit_parse_ulong(v, &u) || u > (unsigned long)WITNESS_DWELL_MAX_MIN)
        return wit_fail(w, 400, "bad_request", "expect_dwell_min is required");
    w->expect_dwell = (int)u;
    w->have_expect_dwell = true;
    if (!wit_field(w, "expect_trims", v, sizeof(v))) return wit_fail(w, 400, "bad_request", "expect_trims is required");
    {
        const char *p = v;
        for (int z = 0; z < WIT_NZ; z++) {
            char *endp = NULL;
            const double t = strtod(p, &endp);
            if (endp == p || !isfinite(t)) return wit_fail(w, 400, "bad_request", "expect_trims: one value per zone");
            w->expect_trim[z] = (float)t;
            p = endp;
            if (z < WIT_NZ - 1) {
                if (*p != ',') return wit_fail(w, 400, "bad_request", "expect_trims: one value per zone");
                p++;
            }
        }
        if (*p != '\0') return wit_fail(w, 400, "bad_request", "expect_trims: one value per zone");
    }
    w->have_expect_trims = true;
    if (wit_field(w, "plan", v, sizeof(v))) {
        if (strcmp(v, "hold") == 0) w->plan_req = WITNESS_PLAN_HOLD;
        else if (strcmp(v, "trim") == 0) w->plan_req = WITNESS_PLAN_TRIM;
        else if (strcmp(v, "trim_hold") == 0) w->plan_req = WITNESS_PLAN_TRIM_HOLD;
        else return wit_fail(w, 400, "bad_request", "plan: hold, trim or trim_hold");
    }
    if (wit_field(w, "learn_big", v, sizeof(v))) {
        if (strcmp(v, "1") == 0) w->learn_big = true;
        else if (strcmp(v, "0") != 0) return wit_fail(w, 400, "bad_request", "learn_big: 0 or 1");
    }
    return true;
}

/* ---- shared state loading ------------------------------------------------------------------------------------------------------------------- */

static void wit_read_learned(wit_work_t *w)
{
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        float l = 0.0f;
        int n = 0;
        if (z < (int)WITNESS_OFFSETS_MAX_ZONES && witness_offsets_get((uint8_t)z, &l, &n) && n > 0) {
            w->l_cur[z] = (double)l;
            w->n_cur[z] = n;
        } else {
            w->l_cur[z] = 0.0;
            w->n_cur[z] = 0;
        }
    }
}

static bool wit_load_run(wit_work_t *w)
{
    if (!live_edit_load(&w->working, &w->ctx)) return wit_fail(w, 409, "not_running", "no active firing");
    if (!profile_executor_witness_snapshot(&w->snap)) return wit_fail(w, 409, "not_running", "no active firing");
    uint32_t tok = 0;
    (void)profile_executor_witness_zone_token(0, &tok);
    w->run = (uint8_t)(tok >> 24);
    w->have_run = tok != 0;
    return true;
}

static bool wit_load_inputs(wit_work_t *w)
{
    const int8_t dummy[WITNESS_SET_CONES] = {0, 1, 2};
    const int8_t *cs = w->snap.cones_frozen ? w->snap.cone_set : dummy;
    if (!profile_executor_witness_look_inputs(cs, &w->in) || !w->in.run_ok) return wit_fail(w, 409, "not_running", "no active firing");
    return true;
}

/* ---- schedule flattening -------------------------------------------------------------------------------------------------------------------- */

/* The ZONE_RAMP segments from cur_seg on (cur_seg < 0: the whole schedule), as witness_seg_t. A segment already holding is passed with its rest. */
static int wit_flatten(const profile_t *p, int cur_seg, bool dwelling, double mean_c, double rem_cur_min, int wseg, witness_seg_t *out, int *peak_idx)
{
    int n = 0;
    *peak_idx = -1;
    const int first = cur_seg < 0 ? 0 : cur_seg;
    for (int i = first; i < (int)p->segment_count && n < WIT_SEG_MAX; i++) {
        const profile_segment_t *s = &p->segments[i];
        if (s->seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) continue;
        witness_seg_t o = {s->target_c, s->ramp_c_per_hr, (float)s->dwell_min};
        if (i == cur_seg && dwelling) {
            o.hold_min = (float)(rem_cur_min > 0.0 ? rem_cur_min : 0.0);
            if (i != wseg) o.target_c = (float)mean_c; /* already holding: no ramp left */
        }
        if (i == wseg) *peak_idx = n;
        out[n++] = o;
    }
    return n;
}

/* ---- setup ---------------------------------------------------------------------------------------------------------------------------------- */

/* The peak segment the witness corrects (the frozen one, else the schedule's peak), or -1 when there is none. */
static int wit_peak_seg(const wit_work_t *w)
{
    const int wseg = w->snap.setup ? (int)w->snap.witness_seg : profile_peak_segment_index(&w->working);
    if (wseg < 0 || wseg >= (int)w->working.segment_count || w->working.segments[wseg].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) return -1;
    return wseg;
}

/* The forecast-closest cone set of the planned schedule (WP10b: shared by setup, which freezes it, and the status poll's cone_set_pre, so the two cannot
 * differ). From the ORIGIN schedule only (H1): the peak hold is the record's scheduled hold once it is frozen, never the working copy's hold, which
 * already carries the witness-added minutes; trims never enter the schedule. A re-setup / Change sets therefore keeps the set unless the origin changed.
 * The origin hold is the stored-slot peak the record captured at run start (it survives a reboot resume, whose working copy carries the previous
 * run's added minutes); the ramps are the working copy's (an Edit that changed the peak is refused as peak_changed). The working copy is restored. */
static bool wit_select_set(wit_work_t *w, int wseg, witness_cone_set_t *cs)
{
    int peak_idx;
    const uint32_t working_hold = w->working.segments[wseg].dwell_min;
    if (w->snap.origin_dwell_min >= 0) w->working.segments[wseg].dwell_min = (uint32_t)w->snap.origin_dwell_min;
    else if (w->snap.setup && w->snap.scheduled_dwell_min >= 0) w->working.segments[wseg].dwell_min = (uint32_t)w->snap.scheduled_dwell_min;
    w->nseg = wit_flatten(&w->working, -1, false, 20.0, 0.0, wseg, w->seg, &peak_idx);
    w->working.segments[wseg].dwell_min = working_hold;
    return witness_select_cone_set(w->seg, w->nseg, WIT_FAST_RATE_C_HR, cs);
}

static bool wit_setup_parse(wit_work_t *w, uint8_t *mask, int *pinned)
{
    char v[32];
    if (!wit_field(w, "zones", v, sizeof(v)) || v[0] == '\0') return wit_fail(w, 400, "no_zone", "choose at least one zone"); /* never default to zone 0 */
    *mask = 0;
    for (const char *p = v; *p;) {
        if (*p < '0' || *p >= '0' + WIT_NZ) return wit_fail(w, 400, "bad_request", "zones: 0..2 separated by commas");
        *mask |= (uint8_t)(1u << (*p - '0'));
        p++;
        if (*p == ',') p++;
        else if (*p != '\0') return wit_fail(w, 400, "bad_request", "zones: 0..2 separated by commas");
    }
    *pinned = -1;
    if (wit_field(w, "control", v, sizeof(v)) && strcmp(v, "all") != 0) {
        if (v[0] < '0' || v[0] >= '0' + WIT_NZ || v[1] != '\0' || !(*mask & (1u << (v[0] - '0'))))
            return wit_fail(w, 400, "bad_request", "control: all or one of the chosen zones");
        *pinned = v[0] - '0';
    }
    return true;
}

/* Decision 62 (owner 2026-12-14, "learned offset from start"): the single learned-offset-only solve of the firing, run by setup. */
typedef struct {
    bool available;
    int dwell_new, plan_kind;
    float trims[WIT_NZ];
} wit_ls_t;
static void wit_ls_propose(wit_work_t *w, int wseg, wit_ls_t *ls);

static esp_err_t wit_setup(httpd_req_t *req, wit_work_t *w)
{
    uint8_t mask = 0;
    int pinned = -1;
    if (!wit_setup_parse(w, &mask, &pinned)) return wit_send_err(req, w);
    if (!wit_load_run(w) || !wit_load_inputs(w)) return wit_send_err(req, w);
    for (int z = 0; z < WIT_NZ; z++) {
        if (!(mask & (1u << z))) continue;
        if (!w->in.z[z].ok || !w->in.z[z].relay_driving || !(w->working.zone_mask & (1u << z))) {
            snprintf(w->err_extra, sizeof(w->err_extra), ",\"zone\":%d", z);
            wit_fail(w, 409, witness_refusal_code(WITNESS_REF_ZONE_INVALID), "that zone is not available for cones");
            return wit_send_err(req, w);
        }
    }
    const int wseg = wit_peak_seg(w);
    if (wseg < 0) {
        wit_fail(w, 409, witness_refusal_code(WITNESS_REF_PEAK_CHANGED), "no peak segment to correct");
        return wit_send_err(req, w);
    }
    if ((int)w->in.segment_index > wseg) {
        wit_fail(w, 409, witness_refusal_code(WITNESS_REF_PAST_PEAK), "the peak is over");
        return wit_send_err(req, w);
    }
    /* The cone set from the planned schedule (cold, from 20 C), before anything is mutated. WP10b: the SAME function the status poll's cone_set_pre uses. */
    witness_cone_set_t cs;
    if (!wit_select_set(w, wseg, &cs)) {
        wit_fail(w, 409, "cone_range", "no cone set fits this peak");
        return wit_send_err(req, w);
    }
    {
        /* WP10b: the set the user ticked ("The cones in each set are ...") is the set that gets frozen, or nothing is: a closed dialog or a reload cannot
         * lose the notice, because the refusal carries the new labels and the page asks again. Checked before anything is mutated. */
        char ec[48];
        const cone_table_entry_t *ca = cone_table_get(cs.guide), *cb = cone_table_get(cs.firing), *cc = cone_table_get(cs.guard);
        /* required: a page cached from before an update must not skip the check */
        if (!wit_field(w, "expect_cones", ec, sizeof(ec)) || ec[0] == '\0') {
            wit_fail(w, 400, "bad_request", "expect_cones is required");
            return wit_send_err(req, w);
        }
        if (ca && cb && cc) {
            char now[48];
            snprintf(now, sizeof(now), "%s,%s,%s", ca->cone_label, cb->cone_label, cc->cone_label);
            if (strcmp(now, ec) != 0) {
                char ea[24], eb[24], ecc[24];
                profiles_http_json_escape(ca->cone_label, ea, sizeof(ea));
                profiles_http_json_escape(cb->cone_label, eb, sizeof(eb));
                profiles_http_json_escape(cc->cone_label, ecc, sizeof(ecc));
                snprintf(w->err_extra, sizeof(w->err_extra), ",\"cone_labels\":[\"%s\",\"%s\",\"%s\"]", ea, eb, ecc);
                wit_fail(w, 409, "cone_set_changed", "the cones to place changed -- check the new set");
                return wit_send_err(req, w);
            }
        }
    }
    wit_read_learned(w);
    double lz0[WITNESS_REC_ZONES];
    for (int z = 0; z < WITNESS_REC_ZONES; z++) lz0[z] = w->l_cur[z];
    /* A store that was never read gives no offsets: L_z0 stays unset and the first look after the store is ready takes it (M4). */
    if (!profile_executor_witness_setup((uint8_t)wseg, mask, witness_offsets_ready() ? lz0 : NULL)) {
        wit_fail(w, 409, witness_refusal_code(WITNESS_REF_PEAK_CHANGED), "cones cannot be placed: the peak is unknown or was changed");
        return wit_send_err(req, w);
    }
    const int cones[WITNESS_SET_CONES] = {cs.guide, cs.firing, cs.guard};
    if (w->snap.cones_frozen &&
        (w->snap.cone_set[0] != cones[0] || w->snap.cone_set[1] != cones[1] || w->snap.cone_set[2] != cones[2])) {
        /* The frozen set changed: the anchoring adds were computed for the old cones. Fail closed (anchor_lost) until the cones are recorded again. */
        for (int z = 0; z < WIT_NZ; z++) s_anchor[z].valid = s_anchor[z].gvalid = false;
    }
    if (profile_executor_witness_freeze_cone_set(cones, live_profile_generation()) != WITNESS_FREEZE_OK ||
        !profile_executor_witness_set_pinned(pinned)) {
        wit_fail(w, 500, "setup_failed", "could not freeze the cone set");
        return wit_send_err(req, w);
    }
    for (int z = 0; z < WIT_NZ; z++) {
        if (!(mask & (1u << z))) s_anchor[z].valid = false; /* an unplaced set loses its anchoring */
    }
    wit_ls_t ls;
    memset(&ls, 0, sizeof(ls));
    wit_ls_propose(w, wseg, &ls);
    (void)profile_executor_witness_snapshot(&w->snap);
    wj(w, "{\"ok\":true,\"seq\":%u,\"gen\":%lu,\"cone_gen\":%lu,\"segment\":%d,\"pinned_zone\":%d,\"placed_mask\":%u,\"cone_set\":[%d,%d,%d],"
          "\"temp_unit\":\"%s\"",
       (unsigned)w->snap.seq, (unsigned long)live_profile_generation(), (unsigned long)w->snap.cone_gen, wseg, (int)w->snap.pinned_zone,
       (unsigned)mask, cones[0], cones[1], cones[2], wit_unit());
    {
        /* WP10b: the labels of the frozen set, so the page names the cones from the answer (never from a literal) */
        wj(w, ",\"cone_labels\":[");
        for (int k = 0; k < WITNESS_SET_CONES; k++) {
            const cone_table_entry_t *ce = cone_table_get(cones[k]);
            char el[24];
            profiles_http_json_escape(ce ? ce->cone_label : "", el, sizeof(el));
            wj(w, "%s\"%s\"", k ? "," : "", el);
        }
        wj(w, "]");
    }
    wj(w, ",\"learned_start\":{\"available\":%s,\"dwell_new_min\":%d,\"plan\":\"%s\",\"trims_c\":[", ls.available ? "true" : "false", ls.available ? ls.dwell_new : -1,
       ls.plan_kind == WITNESS_PLAN_HOLD ? "hold" : ls.plan_kind == WITNESS_PLAN_TRIM ? "trim" : ls.plan_kind == WITNESS_PLAN_TRIM_HOLD ? "trim_hold" : "");
    for (int z = 0; z < WIT_NZ; z++) {
        wj(w, "%s", z ? "," : "");
        wj_c(w, ls.available ? ls.trims[z] : 0.0);
    }
    wj(w, "]}");
    witness_tc_sum_t run;
    (void)profile_executor_witness_tc_summary(NULL, &run);
    wj_tc(w, "tc_run", &run);
    wj(w, "}");
    return wit_send_json(req, w);
}

/* ---- the look: inference, refusals, zone inputs, solve -------------------------------------------------------------------------------------- */

/* Fits per placed zone with the hot-start adds (fail closed when a zone is anchored but its adds were lost). */
static bool wit_build_fits(wit_work_t *w)
{
    for (int z = 0; z < WIT_NZ; z++) {
        for (int k = 0; k < WITNESS_SET_CONES; k++) w->add_f[z][k] = w->add_s[z][k] = 0.0;
        if (!w->snap.hot_start) continue;
        const wit_anchor_t *a = &s_anchor[z];
        if (w->snap.z[z].placed && w->snap.z[z].anchored) {
            if (!a->valid || a->run != w->run) return wit_fail(w, 409, "anchor_lost", "the anchoring of this set was lost: record the cones again");
            for (int k = 0; k < WITNESS_SET_CONES; k++) {
                w->add_f[z][k] = a->df[k];
                w->add_s[z][k] = a->ds[k];
            }
        } else if (a->gvalid && a->run == w->run) {
            w->add_f[z][2] = a->gdf;
            w->add_s[z][2] = a->gds;
        }
    }
    for (int z = 0; z < WIT_NZ; z++) {
        for (int k = 0; k < WITNESS_SET_CONES; k++) {
            w->fit[z][k].cone = (int)w->snap.cone_set[k];
            w->fit[z][k].f = w->in.z[z].f[k] + w->add_f[z][k];
            w->fit[z][k].s = w->in.z[z].s[k] + w->add_s[z][k];
        }
    }
    return true;
}

/* The anchoring-only path (hot start, a requested or driving set not yet anchored): records every unanchored requested set, corrects nothing. */
static bool wit_anchoring(wit_work_t *w, bool apply)
{
    wj(w, "{\"ok\":true,\"anchoring\":true,\"note_code\":\"record_first\",\"temp_unit\":\"%s\",\"sets\":[", wit_unit());
    bool first = true;
    bool any = false;
    for (int z = 0; z < WIT_NZ; z++) {
        if (!(w->req_mask & (1u << z)) || !w->snap.z[z].placed) continue;
        const char *status = "already_anchored";
        double tx_min = NAN;
        if (!w->snap.z[z].anchored) {
            witness_cone_fit_t f0[WITNESS_SET_CONES];
            for (int k = 0; k < WITNESS_SET_CONES; k++) {
                f0[k].cone = (int)w->snap.cone_set[k];
                f0[k].f = w->in.z[z].f[k];
                f0[k].s = w->in.z[z].s[k];
            }
            witness_tx_result_t tx;
            const double d0 = w->snap.z[z].dt_use;
            witness_anchor_solve(f0, w->st[z], d0, w->in.z[z].mean_c, &tx);
            if (tx.status != WITNESS_TX_OK) {
                status = tx.status == WITNESS_TX_LOOK_AGAIN ? "look_again" : "anchor_refused";
            } else {
                tx_min = tx.tx_min;
                status = "preview";
                if (apply) {
                    uint32_t tok = 0;
                    if (profile_executor_witness_zone_token(z, &tok) && profile_executor_witness_commit_anchor(z, tx.tx_min, d0, tok)) {
                        status = "anchored";
                        any = true;
                        s_anchor[z].valid = true;
                        s_anchor[z].run = w->run;
                        for (int k = 0; k < WITNESS_SET_CONES; k++) {
                            double df = 0.0, ds = 0.0;
                            (void)witness_anchor_add((int)w->snap.cone_set[k], tx.tx_min, w->in.z[z].mean_c, &df, &ds);
                            s_anchor[z].df[k] = df;
                            s_anchor[z].ds[k] = ds;
                        }
                        const cone_table_entry_t *ce = cone_table_get((int)w->snap.cone_set[1]);
                        char note[EVENT_LOG_NOTE_LEN + 1];
                        int sti[WITNESS_SET_CONES] = {(int)w->st[z][0], (int)w->st[z][1], (int)w->st[z][2]};
                        (void)witness_rec_note_anchor(note, (int)sizeof(note), ce ? ce->cone_label : "", sti, tx.tx_min);
                        (void)event_log_emit(LOG_STORE_KIND_FIRING, EVENT_LOG_SEV_INFO, EVENT_LOG_SRC_FIRING, EVENT_CODE_FIRING_WITNESS, (uint8_t)z,
                                             witness_rec_event_arg_dwell(w->dwell_old, w->dwell_old), note);
                    } else {
                        status = "stale";
                    }
                }
            }
        }
        wj(w, "%s{\"zone\":%d,\"status\":\"%s\",\"tx_min\":", first ? "" : ",", z, status);
        wj_c(w, tx_min);
        wj(w, "}");
        first = false;
    }
    wj(w, "]");
    if (any) {
        /* Zones without an anchored set: their guard cone gets the largest anchored t_x at their own mean (plan 3.6). */
        (void)profile_executor_witness_snapshot(&w->snap);
        bool anch[WITNESS_SETS_MAX];
        double txs[WITNESS_SETS_MAX];
        for (int z = 0; z < WIT_NZ; z++) {
            anch[z] = w->snap.z[z].placed && w->snap.z[z].anchored;
            txs[z] = anch[z] ? (double)w->snap.z[z].tx_min : 0.0;
        }
        for (int z = 0; z < WIT_NZ; z++) {
            if (anch[z]) continue;
            const double gtx = witness_cap_tx_min(true, false, 0.0, WIT_NZ, anch, txs);
            double df = 0.0, ds = 0.0;
            s_anchor[z].gvalid = isfinite(gtx) && w->in.z[z].mean_valid &&
                                 witness_anchor_add((int)w->snap.cone_set[2], gtx, w->in.z[z].mean_c, &df, &ds);
            s_anchor[z].gdf = df;
            s_anchor[z].gds = ds;
            s_anchor[z].run = w->run;
        }
    }
    /* seq and gen AFTER the commits (an apply moved the record's seq), and the real run summary. */
    {
        witness_rec_snap_t after;
        w->seq_out = profile_executor_witness_snapshot(&after) ? after.seq : w->snap.seq;
    }
    wj(w, ",\"seq\":%u,\"gen\":%lu", (unsigned)w->seq_out, (unsigned long)live_profile_generation());
    {
        witness_tc_sum_t run;
        (void)profile_executor_witness_tc_summary(NULL, &run);
        wj_tc(w, "tc_run", &run);
    }
    wj(w, "}");
    return true;
}

static bool wit_refusals(wit_work_t *w, bool apply)
{
    witness_ref_set_t rs[WITNESS_SETS_MAX];
    int n = 0;
    for (int z = 0; z < WIT_NZ; z++) {
        if (!w->snap.z[z].placed) continue;
        rs[n].in_request = (w->req_mask & (1u << z)) != 0;
        rs[n].pinned = w->snap.pinned_zone == z;
        rs[n].observed_before = w->snap.z[z].observed;
        rs[n].zone_ok = w->in.z[z].ok;
        rs[n].zone_temp_c = w->in.z[z].mean_c;
        rs[n].inf = rs[n].in_request ? w->inf[z].status : WITNESS_INF_OK;
        n++;
    }
    witness_ref_in_t ri;
    memset(&ri, 0, sizeof(ri));
    ri.running = true;
    ri.seg_idx = (int)w->in.segment_index;
    ri.witness_seg = w->wseg;
    ri.peak_seg_now = profile_peak_segment_index(&w->working);
    ri.peak_target_c = w->peak_target_c;
    ri.sets = rs;
    ri.n_sets = n;
    w->refusal = witness_refusal_eval(&ri);
    if (w->refusal == WITNESS_REF_NONE) return true;
    const bool soft = w->refusal == WITNESS_REF_TOO_EARLY || w->refusal == WITNESS_REF_PINNED_UNOBSERVED;
    if (!apply && soft) return true;
    if (w->ls_mode && w->refusal == WITNESS_REF_PINNED_UNOBSERVED) return true; /* the learned start is made before any look: the pin is unobserved by design */ /* a preview reports these as `blocked`; an apply refuses them (409) */
    return wit_fail(w, witness_refusal_http(w->refusal), witness_refusal_code(w->refusal), "the cones cannot be used for a correction now");
}

/* Zone inputs and the trim-solve input, in the WP9 call order: record zone input, THEN the tc fill, then the solve fill. */
static bool wit_build_solve(wit_work_t *w)
{
    const bool dwelling = w->in.dwelling;
    const bool in_peak = (int)w->in.segment_index == w->wseg;
    const double elapsed_s = (dwelling && in_peak) ? (double)w->in.segment_elapsed_s : 0.0;
    const double rem_min = (double)w->dwell_old - elapsed_s / 60.0;
    double cur_rem = 0.0;
    if (dwelling && (int)w->in.segment_index < (int)w->working.segment_count)
        cur_rem = (double)w->working.segments[w->in.segment_index].dwell_min - (double)w->in.segment_elapsed_s / 60.0;
    float slew = 60.0f;
    if (w->working.segments[w->wseg].ramp_c_per_hr > 0.0f) slew = w->working.segments[w->wseg].ramp_c_per_hr;
    memset(&w->ti, 0, sizeof(w->ti));
    /* One flattened schedule for every zone (a segment already holding takes the mean of the usable zones). */
    double msum = 0.0;
    int mn = 0;
    for (int z = 0; z < WIT_NZ; z++)
        if (w->in.z[z].ok && w->in.z[z].mean_valid) {
            msum += (double)w->in.z[z].mean_c;
            mn++;
        }
    w->nseg = wit_flatten(&w->working, (int)w->in.segment_index, dwelling, mn ? msum / mn : 0.0, cur_rem, w->wseg, w->seg, &w->peak_idx);
    const int pi = w->peak_idx;
    for (int z = 0; z < WIT_NZ; z++) {
        const bool placed = w->snap.z[z].placed;
        const bool requested = placed && (w->req_mask & (1u << z));
        w->zmean[z] = w->in.z[z].mean_valid ? (double)w->in.z[z].mean_c : 0.0;
        witness_fc_in_t *fc = &w->fc[z];
        memset(fc, 0, sizeof(*fc));
        fc->seg = w->seg;
        fc->n = w->nseg;
        fc->start_c = (float)w->zmean[z];
        fc->peak_idx = pi;
        fc->dwelling_peak = dwelling && in_peak && pi == 0;
        fc->peak_hold_min = (float)(fc->dwelling_peak ? rem_min : (double)w->dwell_old);
        fc->trim_now_c = w->in.z[z].trim_applied_c;
        fc->trim_final_c = w->working.zone_trim_c[z];
        fc->trim_slew_c_hr = slew;
        fc->fast_rate_c_hr = WIT_FAST_RATE_C_HR;
        witness_zone_in_t *zi = &w->zi[z];
        memset(zi, 0, sizeof(*zi));
        zi->zone = z;
        zi->has_set = placed;
        zi->pinned = placed && w->snap.pinned_zone == z;
        zi->relay_driving = w->in.z[z].relay_driving;
        zi->zone_ok = w->in.z[z].ok;
        zi->stalled = w->in.z[z].stalled;
        zi->f_fire = w->fit[z][1].f;
        zi->s_fire = w->fit[z][1].s;
        zi->f_guard = w->fit[z][2].f;
        zi->s_guard = w->fit[z][2].s;
        zi->fc = fc;
        if (!profile_executor_witness_zone_input(z, requested, requested ? &w->inf[z] : NULL, w->n_cur[z], w->l_cur[z], zi))
            return wit_fail(w, 409, "not_running", "no active firing");
        witness_trim_zone_t *tz = &w->tz[z];
        memset(tz, 0, sizeof(*tz));
        tz->eligible = w->in.z[z].relay_driving && w->in.z[z].ok && (w->working.zone_mask & (1u << z));
        tz->heating = tz->eligible;
        tz->finish_short = w->in.z[z].finish_short;
        tz->duty = w->in.z[z].duty_valid ? w->in.z[z].duty_mean : NAN; /* unknown fails closed for a raise */
        tz->ff_k_dc = w->in.z[z].ff_k_dc;
        tz->max_temp_c = w->in.z[z].max_temp_c;
        tz->target_c = w->peak_target_c;
        tz->trim_now_c = w->working.zone_trim_c[z];
        tz->trim_applied_c = w->in.z[z].trim_applied_c;
        tz->mean_c = (float)w->zmean[z];
        /* The tc fill AFTER the zone input: it rewrites the zone input (lb driver) and sets odd / ahead / step_c. */
        if (!profile_executor_witness_tc_zone_fill(&w->o_ctl, z, requested ? &w->inf[z] : NULL, zi, tz))
            return wit_fail(w, 409, "not_running", "no active firing");
        fc->odd_traj = tz->odd; /* decision 69: forecast follows an odd zone real growing-trim ramp; tz->odd = latch + this look flags */
    }
    witness_solve_in_t *sv = &w->ti.solve;
    if (!profile_executor_witness_solve_fill(sv)) return wit_fail(w, 409, "not_running", "no active firing");
    if (w->force_ls) sv->learned_start = true; /* the learned-start proposal / confirmed apply: the token is taken only when the apply commits */
    sv->zones = w->zi;
    sv->n_zones = WIT_NZ;
    sv->fire_cone = (int)w->snap.cone_set[1];
    sv->guard_cone = (int)w->snap.cone_set[2];
    sv->dwell_min_old = w->dwell_old;
    sv->seg_idx = (int)w->in.segment_index;
    sv->witness_seg = w->wseg;
    sv->dwelling = dwelling;
    sv->segment_elapsed_s = (float)(dwelling ? w->in.segment_elapsed_s : 0.0f);
    w->ti.trim_zone = w->tz;
    w->ti.cross_zone_max_delta_c = w->in.cross_zone_max_delta_c;
    for (int j = 0; j < WIT_NZ; j++)
        for (int z = 0; z < WIT_NZ; z++) w->ti.coupling[j][z] = (j != z) ? w->in.z[j].coupling[z] : NAN;
    witness_trim_solve(&w->ti, &w->to);
    return true;
}

static const witness_plan_t *wit_plan_at(const wit_work_t *w, int kind)
{
    return kind == WITNESS_PLAN_HOLD ? &w->to.hold : (kind == WITNESS_PLAN_TRIM ? &w->to.trim : (kind == WITNESS_PLAN_TRIM_HOLD ? &w->to.trim_hold : NULL));
}

/* The numbers a plan produces: dwell and trims. The plan's own hold output says whether the dwell moves. */
static void wit_plan_numbers(const wit_work_t *w, const witness_plan_t *p, int *dwell, float trims[WIT_NZ])
{
    *dwell = (p && p->valid && p->hold.changed) ? p->hold.new_dwell_min : w->dwell_old;
    for (int z = 0; z < WIT_NZ; z++) trims[z] = (p && p->valid && p->trims_changed) ? (float)p->new_trim_c[z] : w->working.zone_trim_c[z];
}

/* Any set changes the request? i.e. is this look a record-only one. */
static bool wit_plan_changes(const wit_work_t *w, const witness_plan_t *p)
{
    int d;
    float t[WIT_NZ];
    wit_plan_numbers(w, p, &d, t);
    if (d != w->dwell_old) return true;
    for (int z = 0; z < WIT_NZ; z++)
        if (t[z] != w->working.zone_trim_c[z]) return true;
    return false;
}

static const char *wit_note_code(const wit_work_t *w)
{
    bool all_la = true, any = false;
    for (int z = 0; z < WIT_NZ; z++) {
        if (!(w->req_mask & (1u << z)) || !w->snap.z[z].placed) continue;
        any = true;
        if (!w->inf[z].look_again) all_la = false;
    }
    if (any && all_la) return "look_again";
    switch (w->to.hold.hold.note) {
    case WITNESS_NOTE_OBSERVE_ALL: return "observe_all";
    case WITNESS_NOTE_TRIM_FIRST: return "trim_first";
    case WITNESS_NOTE_NO_DRIVER: return "no_driver";
    case WITNESS_NOTE_LOOK_AGAIN: return "look_again";
    default: return "";
    }
}

static void wj_plan(wit_work_t *w, const char *name, int kind)
{
    const witness_plan_t *p = wit_plan_at(w, kind);
    int d;
    float t[WIT_NZ];
    wit_plan_numbers(w, p, &d, t);
    wj(w, "{\"plan\":\"%s\",\"valid\":%s,\"meets\":%s,\"recommended\":%s,\"dwell_new_min\":%d,\"trims_c\":[", name, p && p->valid ? "true" : "false",
       p && p->meets ? "true" : "false", (int)w->to.recommended == kind ? "true" : "false", d);
    for (int z = 0; z < WIT_NZ; z++) {
        wj(w, "%s", z ? "," : "");
        wj_c(w, t[z]);
    }
    wj(w, "],\"limited_by\":\"%s\"}", witness_limited_by_name(p ? p->hold.limited_by : WITNESS_LIM_NONE));
}

/* sets[]: per observed zone, in the plan's units (C): the offset, the forecast ends and the learning step the apply would take. */
static void wj_sets(wit_work_t *w)
{
    const bool dwelling = w->in.dwelling;
    wj(w, ",\"sets\":[");
    bool first = true;
    for (int z = 0; z < WIT_NZ; z++) {
        if (!(w->req_mask & (1u << z)) || !w->snap.z[z].placed) continue;
        const witness_inference_t *inf = &w->inf[z];
        const double dt = w->zi[z].dt_in_use;
        const double gf = witness_forecast_f((int)w->snap.cone_set[2], w->fit[z][2].f, w->fit[z][2].s, dt, &w->fc[z]);
        const double ff = witness_forecast_f((int)w->snap.cone_set[1], w->fit[z][1].f, w->fit[z][1].s, dt, &w->fc[z]);
        witness_learn_in_t li;
        memset(&li, 0, sizeof(li));
        li.l_z0 = (float)w->snap.z[z].lz0;
        li.l_cur = (float)w->l_cur[z];
        li.d = witness_offsets_ready() ? (float)profile_executor_witness_learn_target_preview(z, inf) : NAN; /* the exact value the apply would take (NaN: look-again, or no store yet = no step) */
        li.ramp_time = !dwelling;
        li.learn_big = false;
        li.first_update = !w->snap.z[z].observed;
        li.n_z = w->n_cur[z];
        witness_learn_out_t lo;
        witness_learn_step(&li, &lo);
        wj(w, "%s{\"zone\":%d,\"look_again\":%s,\"dt_c\":", first ? "" : ",", z, inf->look_again ? "true" : "false");
        wj_c(w, inf->dt_new);
        wj(w, ",\"ramp\":%s,\"weight\":%s,\"guard_f_end\":", dwelling ? "false" : "true", dwelling ? "1" : "0.5");
        if (isfinite(gf)) wj(w, "%.3f", gf);
        else wj(w, "null");
        wj(w, ",\"firing_f_end\":");
        if (isfinite(ff)) wj(w, "%.3f", ff);
        else wj(w, "null");
        wj(w, ",\"learn_from_c\":");
        wj_c(w, li.l_cur);
        wj(w, ",\"learn_to_c\":");
        wj_c(w, lo.l_new);
        wj(w, ",\"learn_big\":%s,\"far\":%s}", lo.exceeds_soft ? "true" : "false", lo.far ? "true" : "false");
        first = false;
    }
    wj(w, "]");
}

static void wit_emit_look(wit_work_t *w, bool applied, bool saved)
{
    const witness_plan_t *rec = wit_plan_at(w, (int)w->to.recommended);
    const witness_plan_t *shown = applied ? w->plan : rec;
    int d;
    float t[WIT_NZ];
    wit_plan_numbers(w, shown, &d, t);
    const bool blocked = w->refusal != WITNESS_REF_NONE;
    const char *dir = "none";
    if (shown && shown->valid && shown->hold.changed) dir = shown->hold.action == WITNESS_ACT_LENGTHEN ? "lengthen" : "shorten";
    wj(w, "{\"ok\":true,\"blocked\":");
    if (blocked) wj(w, "\"%s\"", witness_refusal_code(w->refusal));
    else wj(w, "null");
    wj(w, ",\"change\":%s,\"direction\":\"%s\",\"segment\":%d,\"target_c\":", wit_plan_changes(w, shown) ? "true" : "false", dir, w->wseg);
    wj_c(w, w->peak_target_c);
    wj(w, ",\"dwell_old_min\":%d,\"dwell_new_min\":%d,\"end_shift_min\":%d,\"plans\":[", w->dwell_old, d, d - w->dwell_old);
    wj_plan(w, "hold", WITNESS_PLAN_HOLD);
    wj(w, ",");
    wj_plan(w, "trim", WITNESS_PLAN_TRIM);
    wj(w, ",");
    wj_plan(w, "trim_hold", WITNESS_PLAN_TRIM_HOLD);
    wj(w, "],\"driving_zone\":%d,\"capping_zone\":%d,\"hold_c\":", w->to.hold.hold.r_need_zone, w->to.hold.hold.r_cap_zone);
    wj_c(w, w->peak_target_c);
    /* WP10b: the working copy's own trims, what a record-only apply must send as expect_trims (a plan's trims are its own) */
    wj(w, ",\"trims_cur_c\":[");
    for (int z = 0; z < WIT_NZ; z++) {
        wj(w, "%s", z ? "," : "");
        wj_c(w, w->working.zone_trim_c[z]);
    }
    wj(w, "]");
    wj(w, ",\"finish_short\":%s,\"anchoring\":false,\"arrival_waiting\":%s,\"note_code\":\"%s\"", w->in.z[0].finish_short || w->in.z[1].finish_short ||
                                                                                                          w->in.z[2].finish_short
                                                                                                      ? "true"
                                                                                                      : "false",
       (!w->in.dwelling && (int)w->in.segment_index == w->wseg) ? "true" : "false", wit_note_code(w));
    wj_sets(w);
    wj(w, ",\"seq\":%u,\"gen\":%lu,\"temp_unit\":\"%s\"", (unsigned)w->seq_out, (unsigned long)live_profile_generation(), wit_unit());
    witness_tc_sum_t disp;
    witness_rec_tc_pack(&w->o_disp, &disp);
    wj_tc(w, "tc_suspect", &disp);
    witness_tc_sum_t run;
    (void)profile_executor_witness_tc_summary(NULL, &run);
    wj_tc(w, "tc_run", &run);
    if (applied) wj(w, ",\"applied\":true,\"saved\":%s", saved ? "true" : "false");
    else wj(w, ",\"applied\":false");
    /* decision 69: minutes after THIS accepted look at which the page offers the follow-up look (0 = none; a preview or the learned start has none). */
    {
        witness_tc_sum_t last;
        unsigned fu = 0;
        if (applied && !w->ls_mode && profile_executor_witness_tc_summary(&last, NULL)) fu = (unsigned)last.followup_min;
        wj(w, ",\"followup_min\":%u", fu);
    }
    wj(w, "}");
}

/* ---- apply ---------------------------------------------------------------------------------------------------------------------------------- */

static void wit_events(wit_work_t *w, int old_dwell, int new_dwell, const float ot[WIT_NZ], const float nt[WIT_NZ])
{
    const cone_table_entry_t *ce = cone_table_get((int)w->snap.cone_set[1]);
    for (int z = 0; z < WIT_NZ; z++) {
        if (!(w->req_mask & (1u << z)) || !w->snap.z[z].placed) continue;
        char note[EVENT_LOG_NOTE_LEN + 1];
        int sti[WITNESS_SET_CONES] = {(int)w->st[z][0], (int)w->st[z][1], (int)w->st[z][2]};
        (void)witness_rec_note_obs(note, (int)sizeof(note), ce ? ce->cone_label : "", sti, w->inf[z].dt_new, !w->in.dwelling);
        (void)event_log_emit(LOG_STORE_KIND_FIRING, EVENT_LOG_SEV_INFO, EVENT_LOG_SRC_FIRING, EVENT_CODE_FIRING_WITNESS, (uint8_t)z,
                             witness_rec_event_arg_dwell(new_dwell, old_dwell), note);
    }
    for (int z = 0; z < WIT_NZ; z++) {
        if (nt[z] == ot[z]) continue;
        char note[EVENT_LOG_NOTE_LEN + 1];
        (void)witness_rec_note_trim(note, (int)sizeof(note), w->wseg, nt[z]);
        (void)event_log_emit(LOG_STORE_KIND_FIRING, EVENT_LOG_SEV_INFO, EVENT_LOG_SRC_FIRING, EVENT_CODE_FIRING_WITNESS_TRIM, (uint8_t)z,
                             (int32_t)lroundf(nt[z] * 10.0f), note);
    }
}

/* One learning step per observed zone after an accepted commit (sec 7.1). Returns false when a persist failed (saved:false). */
static bool wit_learn_after_commit(wit_work_t *w, const double learn_target[WITNESS_REC_ZONES], const bool first_update[WITNESS_REC_ZONES])
{
    bool saved = true;
    (void)witness_offsets_can_persist(); /* one start attempt per apply: a store that was not ready can recover mid-firing */
    for (int z = 0; z < WIT_NZ; z++) {
        if (!(w->req_mask & (1u << z)) || !w->snap.z[z].placed) continue;
        if (!witness_offsets_ready()) { /* the file was never read: the step would start from a made-up zero (M4) */
            saved = false;
            continue;
        }
        witness_learn_in_t li;
        memset(&li, 0, sizeof(li));
        li.l_z0 = (float)w->snap.z[z].lz0;
        li.l_cur = (float)w->l_cur[z];
        li.d = (float)learn_target[z]; /* NaN for a look-again: the step changes nothing */
        li.ramp_time = !w->in.dwelling;
        li.learn_big = w->learn_big;
        li.first_update = first_update[z];
        li.n_z = w->n_cur[z];
        witness_learn_out_t lo;
        witness_learn_step(&li, &lo);
        if (!lo.changed && lo.n_new == w->n_cur[z]) continue;
        s_undo[z].valid = true;
        s_undo[z].run = w->run;
        s_undo[z].l = (float)w->l_cur[z];
        s_undo[z].n = w->n_cur[z];
        if (witness_offsets_set((uint8_t)z, lo.l_new, lo.n_new) != ESP_OK) saved = false;
        if (lo.changed) {
            char note[EVENT_LOG_NOTE_LEN + 1];
            (void)witness_rec_note_learn(note, (int)sizeof(note), z, (w->learn_big && lo.exceeds_soft) ? WITNESS_LEARN_NOTE_BIG : WITNESS_LEARN_NOTE_N,
                                         lo.l_new, lo.n_new);
            (void)event_log_emit(LOG_STORE_KIND_FIRING, EVENT_LOG_SEV_INFO, EVENT_LOG_SRC_FIRING, EVENT_CODE_FIRING_WITNESS_LEARN, (uint8_t)z,
                                 (int32_t)lroundf(lo.l_new * 10.0f), note);
        }
    }
    return saved;
}

static bool wit_stale(wit_work_t *w, const char *msg)
{
    snprintf(w->err_extra, sizeof(w->err_extra), ",\"seq\":%u,\"gen\":%lu", (unsigned)w->snap.seq, (unsigned long)live_profile_generation());
    return wit_fail(w, 409, "stale", msg);
}

/* Choose the plan, check the numbers against what the page saw, the diff check, the core. Fills w->plan / kind / dwell_new / trim_new / changed. */
static bool wit_apply_prepare(wit_work_t *w)
{
    const witness_plan_t *rec = wit_plan_at(w, (int)w->to.recommended);
    w->plan = NULL;
    w->kind = -1;
    if (w->to.ok && rec && rec->valid && wit_plan_changes(w, rec)) {
        /* Something would change: the user chose a plan (never defaulted). */
        if (w->plan_req < 0) return wit_fail(w, 400, "bad_request", "plan is required");
        const witness_plan_t *p = wit_plan_at(w, w->plan_req);
        if (!p || !p->valid) return wit_fail(w, 409, "plan_unavailable", "that plan is not available now");
        w->plan = p;
        w->kind = w->plan_req;
    } else if (w->to.ok && rec && rec->valid && w->plan_req >= 0) {
        /* Record-only: plan is ignored. */
    }
    wit_plan_numbers(w, w->plan, &w->dwell_new, w->trim_new);
    w->changed = w->plan != NULL && wit_plan_changes(w, w->plan);
    /* staleness: the recomputed numbers against what the page showed */
    if (abs(w->dwell_new - w->expect_dwell) > 1) return wit_stale(w, "the correction changed since the preview -- preview again");
    for (int z = 0; z < WIT_NZ; z++)
        if (fabsf(w->trim_new[z] - w->expect_trim[z]) > 0.5f) return wit_stale(w, "the correction changed since the preview -- preview again");
    if (!w->changed) return true;
    /* The route's own cap on what one apply may add (45 min a correction, the firing's headroom): the diff check only bounds +-60, so a forged or
     * mis-computed plan is stopped here as well. */
    {
        const int add = w->dwell_new - w->dwell_old;
        if (add > WITNESS_ADD_MAX_MIN || (add > 0 && add > (int)w->snap.headroom_min)) return wit_fail(w, 409, "diff", "the correction is outside what a cone look may change");
    }
    /* the candidate, then the diff check with the SAME tz[] (step_c, ahead) as the solve (decision 68) */
    w->cand = w->working;
    w->cand.segments[w->wseg].dwell_min = (uint32_t)w->dwell_new;
    bool tchg = false, nonzero = false;
    for (int z = 0; z < WIT_NZ; z++) {
        if (w->trim_new[z] != w->working.zone_trim_c[z]) tchg = true;
        w->cand.zone_trim_c[z] = w->trim_new[z];
        if (w->trim_new[z] != 0.0f) nonzero = true;
    }
    int new_seg = (int)w->working.trim_seg;
    if (tchg) new_seg = (nonzero || w->working.trim_seg != PROFILE_TRIM_SEG_NONE) ? w->wseg : (int)PROFILE_TRIM_SEG_NONE;
    w->cand.trim_seg = (uint8_t)new_seg;
    const double elapsed_min = witness_dwell_elapsed_min((int)w->in.segment_index, w->wseg, w->in.dwelling, w->in.segment_elapsed_s);
    if (!witness_candidate_diff_trims_ok(&w->working, &w->cand, w->wseg, elapsed_min, w->tz,
                                         w->working.zone_trim_c, w->cand.zone_trim_c, WIT_NZ, (int)w->working.trim_seg, new_seg,
                                         w->in.cross_zone_max_delta_c))
        return wit_fail(w, 409, "diff", "the correction is outside what a cone look may change");
    return true;
}

/* ---- the learned-start correction (decision 62, sec 7.1) ------------------------------------------------------------------------------------ */

/* Eligible now: set up, the single solve not taken, not a hot start, NO look committed this firing (the record's run-level latch, which unplacing
 * a zone never clears), not dwelling, at the start of the peak segment, no observed zone, and a placed zone has a learned offset. */
static bool wit_ls_eligible(const wit_work_t *w)
{
    if (!w->snap.setup || w->snap.pre_done || w->snap.hot_start || w->snap.look_committed || w->in.dwelling) return false;
    if (w->snap.witness_seg == WITNESS_REC_SEG_NONE || (int)w->in.segment_index != (int)w->snap.witness_seg) return false;
    bool any = false;
    for (int z = 0; z < WIT_NZ; z++) {
        if (!w->snap.z[z].placed) continue;
        if (w->snap.z[z].observed) return false;
        if (w->n_cur[z] > 0) any = true;
    }
    return any;
}

/* The solve of the learned-start request: no zone requested, learned_start forced on (the token is taken only by a confirmed apply). */
static bool wit_ls_solve(wit_work_t *w)
{
    int n_z[WITNESS_REC_ZONES];
    double l_z[WITNESS_REC_ZONES];
    w->req_mask = 0;
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        w->infp[z] = NULL;
        n_z[z] = w->n_cur[z];
        l_z[z] = w->l_cur[z];
    }
    if (!profile_executor_witness_tc_eval(w->infp, n_z, l_z, &w->o_ctl, &w->o_disp, &w->tc_token)) return wit_fail(w, 409, "not_running", "no active firing");
    w->force_ls = true;
    const bool ok = wit_build_solve(w);
    w->force_ls = false;
    return ok;
}

/* Setup only REPORTS the proposal (learned_start.available with the proposed dwell and trims): nothing is applied without the user's confirmation. */
static void wit_ls_propose(wit_work_t *w, int wseg, wit_ls_t *ls)
{
    ls->available = false;
    ls->dwell_new = -1;
    ls->plan_kind = -1;
    (void)profile_executor_witness_snapshot(&w->snap);
    if (wit_load_inputs(w)) {
        w->wseg = wseg;
        w->dwell_old = (int)w->working.segments[wseg].dwell_min;
        w->peak_target_c = w->working.segments[wseg].target_c;
        if (wit_ls_eligible(w) && wit_build_fits(w) && wit_ls_solve(w)) {
            const witness_plan_t *rec = wit_plan_at(w, (int)w->to.recommended);
            if (w->to.ok && rec && rec->valid && wit_plan_changes(w, rec)) {
                ls->available = true;
                ls->plan_kind = (int)w->to.recommended;
                wit_plan_numbers(w, rec, &ls->dwell_new, ls->trims);
            }
        }
    }
    w->err_http = 0; /* the setup itself succeeded */
    w->err_code = NULL;
    w->err_msg[0] = '\0';
    w->err_extra[0] = '\0';
}

/* preview / apply with learned_start=1. The apply is confirmed like any other: seq, gen, expect_dwell_min, expect_trims, plan. */
static esp_err_t wit_look_ls(httpd_req_t *req, wit_work_t *w, bool apply)
{
    if (!wit_ls_eligible(w)) {
        wit_fail(w, 409, "learned_start_unavailable", "the learned-offset start is not available now");
        return wit_send_err(req, w);
    }
    if (!wit_ls_solve(w)) return wit_send_err(req, w);
    if (!wit_refusals(w, apply)) return wit_send_err(req, w); /* peak_changed / past_peak / zone_invalid are refused here too (N2) */
    if (!apply) {
        w->seq_out = w->snap.seq;
        wit_emit_look(w, false, true);
        return wit_send_json(req, w);
    }
    const witness_plan_t *rec = wit_plan_at(w, (int)w->to.recommended);
    if (!(w->to.ok && rec && rec->valid && wit_plan_changes(w, rec))) {
        wit_fail(w, 409, "no_change", "the learned offsets change nothing");
        return wit_send_err(req, w);
    }
    if (!wit_apply_prepare(w)) return wit_send_err(req, w);
    const int old_dwell = w->dwell_old;
    const float *ot = w->working.zone_trim_c;
    if (!w->changed) {
        wit_fail(w, 409, "no_change", "the learned offsets change nothing");
        return wit_send_err(req, w);
    }
    if (cfg_fs_http_refuse_if_unmounted(req)) return ESP_OK;
    char err[160] = {0};
    if (!live_edit_apply(&w->cand, &w->ctx, err, sizeof(err))) {
        wit_fail(w, 409, "core", err[0] ? err : "the live edit refused the change");
        return wit_send_err(req, w);
    }
    /* The edit is in: the minutes are counted whatever happens next (fail-safe), THEN the one-shot is spent. */
    if (w->dwell_new > old_dwell) profile_executor_witness_note_added(w->dwell_new - old_dwell);
    if (w->dwell_new != old_dwell) profile_executor_witness_note_net(old_dwell, w->dwell_new);
    const bool took = profile_executor_witness_spend_learned_start(true);
    char note[EVENT_LOG_NOTE_LEN + 1];
    snprintf(note, sizeof(note), "learned start");
    int dz = w->to.hold.hold.r_need_zone;
    if (dz < 0 || dz >= WIT_NZ) dz = 0;
    (void)event_log_emit(LOG_STORE_KIND_FIRING, EVENT_LOG_SEV_INFO, EVENT_LOG_SRC_FIRING, EVENT_CODE_FIRING_WITNESS, (uint8_t)dz,
                         witness_rec_event_arg_dwell(w->dwell_new, old_dwell), note);
    wit_events(w, old_dwell, w->dwell_new, ot, w->trim_new);
    {
        witness_rec_snap_t after;
        w->seq_out = profile_executor_witness_snapshot(&after) ? after.seq : w->snap.seq;
    }
    if (!took) {
        wit_stale(w, "the correction was applied but the firing moved on -- reload");
        return wit_send_err(req, w);
    }
    wit_emit_look(w, true, true);
    return wit_send_json(req, w);
}

static esp_err_t wit_look(httpd_req_t *req, wit_work_t *w, bool apply)
{
    if (!wit_parse_look_fields(w, apply) || !wit_load_run(w)) return wit_send_err(req, w);
    if (!w->snap.setup || !w->snap.cones_frozen) {
        wit_fail(w, 409, witness_refusal_code(WITNESS_REF_NO_SET), "place the cone sets first");
        return wit_send_err(req, w);
    }
    if ((unsigned long)w->snap.seq != w->seq) {
        wit_stale(w, "the sets changed since you looked -- reload");
        return wit_send_err(req, w);
    }
    if (apply && w->gen != (unsigned long)live_profile_generation()) {
        wit_stale(w, LIVE_GEN_STALE_MSG);
        return wit_send_err(req, w);
    }
    for (int z = 0; z < WIT_NZ; z++)
        if ((w->req_mask & (1u << z)) && !w->snap.z[z].placed) {
            wit_fail(w, 409, witness_refusal_code(WITNESS_REF_NO_SET), "no cones are placed beside that zone");
            return wit_send_err(req, w);
        }
    if (!wit_load_inputs(w)) return wit_send_err(req, w);
    w->wseg = (int)w->snap.witness_seg;
    if (w->wseg >= (int)w->working.segment_count || w->working.segments[w->wseg].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) {
        wit_fail(w, 409, witness_refusal_code(WITNESS_REF_PEAK_CHANGED), "the peak segment changed");
        return wit_send_err(req, w);
    }
    w->dwell_old = (int)w->working.segments[w->wseg].dwell_min;
    w->peak_target_c = w->working.segments[w->wseg].target_c;
    wit_read_learned(w);
    /* Invalidation mid-firing (a calibration change cleared the learned offset): L_z0 follows it, or the next step would restore the old one. */
    /* Only on a real mismatch: while the store has not read its file yet, "no offset" means "not known" and L_z0 stays (M4). */
    if (witness_offsets_ready()) {
        bool lz0_reset = false;
        for (int z = 0; z < WIT_NZ; z++)
            if (w->snap.z[z].placed && w->n_cur[z] == 0 && w->snap.z[z].lz0 != 0.0f) {
                (void)profile_executor_witness_set_lz0(z, 0.0);
                lz0_reset = true;
            }
        for (int z = 0; z < WIT_NZ; z++)
            if (w->snap.z[z].placed && !w->snap.z[z].lz0_set) {
                (void)profile_executor_witness_set_lz0(z, w->l_cur[z]);
                lz0_reset = true;
            }
        if (lz0_reset) (void)profile_executor_witness_snapshot(&w->snap); /* set_lz0 moved the record's seq: report the current one (L2) */
    }
    if (!wit_build_fits(w)) return wit_send_err(req, w);
    if (w->ls_mode) return wit_look_ls(req, w, apply);

    /* hot-start gate */
    bool in_req[WITNESS_SETS_MAX], anch[WITNESS_SETS_MAX], drv[WITNESS_SETS_MAX];
    int np = 0;
    bool any_pinned = false;
    for (int z = 0; z < WIT_NZ; z++)
        if (w->snap.z[z].placed && w->snap.pinned_zone == z) any_pinned = true;
    for (int z = 0; z < WIT_NZ; z++) {
        if (!w->snap.z[z].placed) continue;
        in_req[np] = (w->req_mask & (1u << z)) != 0;
        anch[np] = w->snap.z[z].anchored;
        drv[np] = in_req[np] || w->snap.z[z].observed || (any_pinned && w->snap.pinned_zone == z);
        np++;
    }
    const witness_apply_gate_t gate = witness_apply_gate(w->snap.hot_start, np, in_req, anch, drv);
    if (gate.anchoring_only) {
        if ((int)w->in.segment_index > w->wseg) {
            wit_fail(w, 409, witness_refusal_code(WITNESS_REF_PAST_PEAK), "the peak is over");
            return wit_send_err(req, w);
        }
        (void)wit_anchoring(w, apply);
        return wit_send_json(req, w);
    }

    /* inference per requested zone (mutates nothing) */
    for (int z = 0; z < WIT_NZ; z++) {
        w->infp[z] = NULL;
        if (!(w->req_mask & (1u << z))) continue;
        if (!profile_executor_witness_infer(z, w->fit[z], w->st[z], w->l_cur[z], &w->inf[z], &w->ztok[z]))
        {
            wit_fail(w, 409, "not_running", "no active firing");
            return wit_send_err(req, w);
        }
        w->infp[z] = &w->inf[z];
    }
    if (!wit_refusals(w, apply)) {
        if (apply && w->refusal == WITNESS_REF_IMPLAUSIBLE) { /* decision 70: a gross high-side refusal still counts as a look */
            int nz[WITNESS_REC_ZONES];
            double lz[WITNESS_REC_ZONES];
            for (int z = 0; z < WITNESS_REC_ZONES; z++) {
                nz[z] = w->n_cur[z];
                lz[z] = w->l_cur[z];
            }
            if (profile_executor_witness_note_implausible(w->infp, nz, lz)) profile_executor_witness_suspect_persist();
        }
        return wit_send_err(req, w);
    }
    const bool blocked = w->refusal != WITNESS_REF_NONE;
    int n_z[WITNESS_REC_ZONES];
    double l_z[WITNESS_REC_ZONES];
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        n_z[z] = w->n_cur[z];
        l_z[z] = w->l_cur[z];
    }
    if (!profile_executor_witness_tc_eval(w->infp, n_z, l_z, &w->o_ctl, &w->o_disp, &w->tc_token)) {
        wit_fail(w, 409, "not_running", "no active firing");
        return wit_send_err(req, w);
    }
    if (!wit_build_solve(w)) return wit_send_err(req, w);
    if (blocked) {
        /* too_early / pinned_unobserved reach here only as a preview (the apply refused them above): sets[] wants the zone inputs, the plans are void. */
        w->to.recommended = WITNESS_PLAN_NONE;
        w->to.hold.valid = w->to.trim.valid = w->to.trim_hold.valid = false;
    }
    if (!apply) {
        w->seq_out = w->snap.seq;
        wit_emit_look(w, false, true);
        return wit_send_json(req, w);
    }
    if (!wit_apply_prepare(w)) return wit_send_err(req, w);
    const int old_dwell = w->dwell_old;
    const float *ot = w->working.zone_trim_c;
    if (w->changed) {
        if (cfg_fs_http_refuse_if_unmounted(req)) return ESP_OK; /* 503 naming the cause, before anything is forked */
        char err[160] = {0};
        if (!live_edit_apply(&w->cand, &w->ctx, err, sizeof(err))) {
            wit_fail(w, 409, "core", err[0] ? err : "the live edit refused the change");
            return wit_send_err(req, w);
        }
    }
    double learn_target[WITNESS_REC_ZONES];
    bool first_update[WITNESS_REC_ZONES];
    const bool committed = profile_executor_witness_commit_look(w->tc_token, w->ztok, w->infp, n_z, l_z, learn_target, first_update);
    profile_executor_witness_suspect_persist(); /* decision 70: a counted gross look reaches flash now, not only at run end */
    /* The live edit is already in the working copy: the headroom and the net minutes follow it even when the record's commit was refused (L1,
     * fail-safe: the firing's added minutes are never under-counted). */
    if (w->changed) {
        if (w->dwell_new > old_dwell) profile_executor_witness_note_added(w->dwell_new - old_dwell);
        if (w->dwell_new != old_dwell) profile_executor_witness_note_net(old_dwell, w->dwell_new);
    }
    if (!committed) {
        wit_stale(w, w->changed ? "the correction was applied but the look could not be recorded -- reload" : "the firing moved on while this was applied -- reload");
        return wit_send_err(req, w);
    }
    const bool saved = wit_learn_after_commit(w, learn_target, first_update);
    wit_events(w, old_dwell, w->dwell_new, ot, w->trim_new);
    {
        witness_rec_snap_t after;
        w->seq_out = profile_executor_witness_snapshot(&after) ? after.seq : w->snap.seq;
    }
    wit_emit_look(w, true, saved);
    return wit_send_json(req, w);
}

/* ---- learn_undo / reset_learned ------------------------------------------------------------------------------------------------------------- */

static esp_err_t wit_learn_edit(httpd_req_t *req, wit_work_t *w, bool undo)
{
    char v[16];
    if (!wit_field(w, "zone", v, sizeof(v)) || v[0] == '\0') {
        wit_fail(w, 400, "no_zone", "choose a zone"); /* never default to zone 0 */
        return wit_send_err(req, w);
    }
    int first = 0, last = WIT_NZ - 1;
    if (strcmp(v, "all") == 0 && !undo) {
        /* every zone */
    } else if (v[0] >= '0' && v[0] < '0' + WIT_NZ && v[1] == '\0') {
        first = last = v[0] - '0';
    } else {
        wit_fail(w, 400, "bad_request", undo ? "zone: 0..2" : "zone: 0..2 or all");
        return wit_send_err(req, w);
    }
    (void)profile_executor_witness_snapshot(&w->snap);
    uint32_t tok = 0;
    (void)profile_executor_witness_zone_token(0, &tok);
    w->run = (uint8_t)(tok >> 24);
    w->have_run = tok != 0;
    wit_read_learned(w);
    bool saved = true;
    wj(w, "{\"ok\":true,\"zones\":[");
    for (int z = first; z <= last; z++) {
        float new_l = 0.0f;
        int new_n = 0;
        if (undo) {
            if (!s_undo[z].valid || s_undo[z].run != w->run || !w->have_run) {
                wit_fail(w, 409, "no_undo", "nothing to undo for that zone");
                return wit_send_err(req, w);
            }
            new_l = s_undo[z].l;
            new_n = s_undo[z].n;
        }
        const float old_l = (float)w->l_cur[z];
        const int old_n = w->n_cur[z];
        const bool store_was_ready = witness_offsets_ready(); /* an unread store reports zeros: they are no state to undo back to */
        bool ram_changed = false;
        const esp_err_t set_err = witness_offsets_set_ex((uint8_t)z, new_l, new_n, &ram_changed);
        const bool wrote = set_err == ESP_OK;
        if (!wrote) saved = false;
        /* WP8b LOW-5: L_z0 follows the store unless the store refused BEFORE taking its lock (bad argument, unread file, or an
         * unknown stamp for a learned value); a failed write after the RAM table already holds the value still follows. */
        const bool refused = set_err == ESP_ERR_INVALID_ARG ||
                             (set_err == ESP_ERR_INVALID_STATE && !ram_changed && (!witness_offsets_ready() || new_n > 0));
        /* one level: an undo spends the undo; a reset can itself be undone */
        s_undo[z].valid = !undo && store_was_ready;
        s_undo[z].run = w->run;
        s_undo[z].l = old_l;
        s_undo[z].n = old_n;
        if (!refused) (void)profile_executor_witness_set_lz0(z, (double)new_l); /* L_z0 follows, or the next apply overwrites the change */
        char note[EVENT_LOG_NOTE_LEN + 1];
        (void)witness_rec_note_learn(note, (int)sizeof(note), z, undo ? WITNESS_LEARN_NOTE_UNDO : WITNESS_LEARN_NOTE_RESET, new_l, new_n);
        (void)event_log_emit(LOG_STORE_KIND_FIRING, EVENT_LOG_SEV_INFO, EVENT_LOG_SRC_FIRING, EVENT_CODE_FIRING_WITNESS_LEARN, (uint8_t)z,
                             (int32_t)lroundf(new_l * 10.0f), note);
        wj(w, "%s{\"zone\":%d,\"l_c\":", z > first ? "," : "", z);
        wj_c(w, new_l);
        wj(w, ",\"n\":%d,\"undo\":%s}", new_n, s_undo[z].valid ? "true" : "false");
    }
    (void)profile_executor_witness_snapshot(&w->snap);
    wj(w, "],\"saved\":%s,\"seq\":%u,\"temp_unit\":\"%s\"}", saved ? "true" : "false", (unsigned)w->snap.seq, wit_unit());
    return wit_send_json(req, w);
}

/* ---- the route ------------------------------------------------------------------------------------------------------------------------------ */

/* ---- GET /api/profile_exec witness object: the learned-start offer and the predicted cones (read-only, nothing is written on a status poll) ------ */

/* The offer costs a solve, so it is cached per (record seq, segment, dwelling, placed / observed masks, flags, run key, live working-copy generation and
 * the profile-store change epoch) for 20 s. Every route action drops it (wit_cache_invalidate(): a learn undo / reset changes the inputs without moving
 * the seq), and the key moves by itself on a live-edit save / apply / fork / decide (the generation) and on a profile delete (the epoch). The buffer lives
 * in PSRAM, allocated on first use under s_lock, so it costs no .dram0.bss. */
#define WIT_CACHE_JSON 448
typedef struct {
    bool valid;
    uint16_t seq;
    uint8_t seg, placed, observed;
    bool dwelling, pre_done, hot;
    uint64_t run_key;
    uint32_t live_gen, epoch;
    uint32_t t_ms;
    char json[WIT_CACHE_JSON];
} wit_cache_t;
static wit_cache_t *s_cache;

/* WP10b: the forecast-closest cone set the status poll shows before (and for Change sets, after) setup. Computing it costs the schedule flatten and the
 * forecast of every cone, so it is cached per (run, record seq, live working-copy generation, profile-store epoch) and dropped by every route action. In
 * PSRAM like the cache above (no .dram0.bss). `reason` is 0 for a usable set, else a WIT_PRE_* code. */
enum { WIT_PRE_OK = 0, WIT_PRE_NO_PEAK = 1, WIT_PRE_CONE_RANGE = 2 };
typedef struct {
    bool valid;
    uint8_t reason;
    int16_t wseg;
    int8_t cones[WITNESS_SET_CONES];
    uint16_t seq;
    uint64_t run_key;
    uint32_t live_gen, epoch;
} wit_pre_t;
static wit_pre_t *s_pre;

static void wit_cache_invalidate(void)
{
    wit_cache_t *c = s_cache;
    if (c != NULL) c->valid = false;
    wit_pre_t *p = s_pre;
    if (p != NULL) p->valid = false;
}

static size_t wit_extra_put(char *json, size_t cap, size_t o, const char *s)
{
    const size_t n = strlen(s);
    if (o + n >= cap) return o;
    memcpy(json + o, s, n + 1);
    return o + n;
}

/* Append to buf at *n; false (and nothing written past the end) when the text does not fit. The room is checked before the first write. */
static bool wit_app(char *buf, size_t cap, size_t *n, const char *fmt, ...)
{
    if (*n + 1u >= cap) return false;
    va_list ap;
    va_start(ap, fmt);
    const int k = vsnprintf(buf + *n, cap - *n, fmt, ap);
    va_end(ap);
    if (k < 0 || (size_t)k >= cap - *n) {
        buf[*n] = '\0';
        return false;
    }
    *n += (size_t)k;
    return true;
}

/* WP10b: `"cone_set_pre":["5","6","7"],` (labels, guide / firing / guard) or `"cone_set_pre":null,"cone_set_pre_reason":"<code>",` -- the set setup would freeze
 * now, from wit_select_set(), the very function setup calls. Never a literal: when it cannot be worked out the reason says why and the page disables setup.
 * Reasons: busy (a route action holds the lock), not_running, no_peak, past_peak, cone_range, no_memory. At most ~80 B (DASHBOARD_JSON_WITNESS_HOOK_BUDGET). */
static size_t wit_pre_emit(char *json, size_t cap, size_t o, const profile_exec_status_t *st, uint64_t run_key)
{
    char out[96];
    const char *reason = NULL;
    if (st->state != PROFILE_EXEC_RUNNING && st->state != PROFILE_EXEC_PAUSED) return wit_extra_put(json, cap, o, "\"cone_set_pre\":null,\"cone_set_pre_reason\":\"not_running\",");
    if (s_lock == NULL || xSemaphoreTake(s_lock, 0) != pdTRUE) return wit_extra_put(json, cap, o, "\"cone_set_pre\":null,\"cone_set_pre_reason\":\"busy\",");
    const uint32_t live_gen = (uint32_t)live_profile_generation();
    const uint32_t epoch = live_profile_change_epoch();
    wit_pre_t *p = s_pre;
    if (p == NULL) {
        p = heap_caps_malloc(sizeof(*p), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p != NULL) {
            memset(p, 0, sizeof(*p));
            s_pre = p;
        }
    }
    if (p == NULL) {
        reason = "no_memory";
    } else if (!(p->valid && p->seq == st->witness_seq && p->run_key == run_key && p->live_gen == live_gen && p->epoch == epoch)) {
        p->valid = false;
        wit_work_t *w = heap_caps_malloc(sizeof(*w), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (w == NULL) {
            reason = "no_memory";
        } else {
            memset(w, 0, sizeof(*w));
            if (!wit_load_run(w)) {
                reason = "not_running"; /* not cached: the run may be readable on the next poll */
            } else {
                witness_cone_set_t cs;
                const int wseg = wit_peak_seg(w);
                p->reason = WIT_PRE_OK;
                p->wseg = (int16_t)wseg;
                if (wseg < 0) p->reason = WIT_PRE_NO_PEAK;
                else if (!wit_select_set(w, wseg, &cs)) p->reason = WIT_PRE_CONE_RANGE;
                else {
                    p->cones[0] = (int8_t)cs.guide;
                    p->cones[1] = (int8_t)cs.firing;
                    p->cones[2] = (int8_t)cs.guard;
                }
                p->seq = st->witness_seq;
                p->run_key = run_key;
                p->live_gen = live_gen;
                p->epoch = epoch;
                p->valid = true;
            }
            heap_caps_free(w);
        }
    }
    if (reason == NULL) {
        if (p->reason == WIT_PRE_NO_PEAK) reason = "no_peak";
        else if (p->reason == WIT_PRE_CONE_RANGE) reason = "cone_range";
        else if ((int)st->segment_index > (int)p->wseg) reason = "past_peak"; /* setup refuses it too: the peak is over */
    }
    if (reason == NULL) {
        const cone_table_entry_t *a = cone_table_get(p->cones[0]), *b = cone_table_get(p->cones[1]), *c2 = cone_table_get(p->cones[2]);
        if (a == NULL || b == NULL || c2 == NULL) reason = "no_peak";
        else {
            char ea[24], eb[24], ec2[24];
            profiles_http_json_escape(a->cone_label, ea, sizeof(ea));
            profiles_http_json_escape(b->cone_label, eb, sizeof(eb));
            profiles_http_json_escape(c2->cone_label, ec2, sizeof(ec2));
            snprintf(out, sizeof(out), "\"cone_set_pre\":[\"%s\",\"%s\",\"%s\"],", ea, eb, ec2);
        }
    }
    if (reason != NULL) snprintf(out, sizeof(out), "\"cone_set_pre\":null,\"cone_set_pre_reason\":\"%s\",", reason);
    xSemaphoreGive(s_lock);
    return wit_extra_put(json, cap, o, out);
}

static size_t wit_witness_extra_placed(char *json, size_t cap, size_t o, const profile_exec_status_t *st)
{
    if (st->witness_placed_mask == 0) return o;
    const uint64_t run_key = profile_executor_run_key();
    {
        /* The run identity the page scopes its follow-up reminder to: run_id << 32 | run_started_unix_s. Sent as a STRING: it can pass 2^53, which a JS
         * number would round. */
        char rb[40];
        snprintf(rb, sizeof(rb), "\"run\":\"%llu\",", (unsigned long long)run_key);
        o = wit_extra_put(json, cap, o, rb);
    }
    static const char k_none[] = "\"learned_start\":{\"available\":false},";
    const bool ls_ok = !(st->witness_pre_done || st->witness_hot_start || st->witness_observed_mask != 0 || st->witness_seg == 0xFF || st->dwelling);
    if (!ls_ok && (st->witness_hot_start || !st->witness_cones_frozen)) return wit_extra_put(json, cap, o, k_none); /* nothing predictable either */
    /* A route action is running: answer plainly. The lock is taken BEFORE the cache is read, so a lookup never races an action's invalidation. */
    if (s_lock == NULL || xSemaphoreTake(s_lock, 0) != pdTRUE) return wit_extra_put(json, cap, o, k_none);
    const uint32_t now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    const uint32_t live_gen = (uint32_t)live_profile_generation();
    const uint32_t epoch = live_profile_change_epoch();
    wit_cache_t *c = s_cache;
    if (c != NULL && c->valid && c->seq == st->witness_seq && c->seg == st->segment_index && c->placed == st->witness_placed_mask &&
        c->observed == st->witness_observed_mask && c->dwelling == st->dwelling && c->hot == st->witness_hot_start && c->pre_done == st->witness_pre_done &&
        c->run_key == run_key && c->live_gen == live_gen && c->epoch == epoch && (uint32_t)(now_ms - c->t_ms) < 20000u) {
        o = wit_extra_put(json, cap, o, c->json);
        xSemaphoreGive(s_lock);
        return o;
    }
    if (c == NULL) {
        c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (c == NULL) {
            xSemaphoreGive(s_lock);
            return wit_extra_put(json, cap, o, k_none);
        }
        memset(c, 0, sizeof(*c));
        s_cache = c;
    }
    c->valid = false;
    wit_work_t *w = heap_caps_malloc(sizeof(*w), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (w == NULL) {
        xSemaphoreGive(s_lock);
        return wit_extra_put(json, cap, o, k_none);
    }
    memset(w, 0, sizeof(*w));
    wit_ls_t ls;
    memset(&ls, 0, sizeof(ls));
    bool loaded;
    if (ls_ok) {
        loaded = wit_load_run(w);
        if (loaded && w->snap.setup && w->snap.witness_seg != WITNESS_REC_SEG_NONE && (int)w->snap.witness_seg < (int)w->working.segment_count) {
            wit_read_learned(w);
            wit_ls_propose(w, (int)w->snap.witness_seg, &ls);
        }
    } else {
        loaded = profile_executor_witness_snapshot(&w->snap); /* the predicted cones need only the frozen set */
    }
    if (!loaded) { /* the run is gone or not readable right now: say nothing more and cache nothing */
        heap_caps_free(w);
        xSemaphoreGive(s_lock);
        return wit_extra_put(json, cap, o, k_none);
    }
    char *j = c->json;
    size_t n = 0;
    bool fit = true;
    if (!ls_ok) {
        fit = wit_app(j, sizeof(c->json), &n, "%s", k_none);
    } else {
        fit = wit_app(j, sizeof(c->json), &n, "\"learned_start\":{\"available\":%s,\"dwell_new_min\":%d,\"plan\":\"%s\",\"trims_c\":[", ls.available ? "true" : "false",
                      ls.available ? ls.dwell_new : -1,
                      ls.plan_kind == WITNESS_PLAN_HOLD ? "hold" : ls.plan_kind == WITNESS_PLAN_TRIM ? "trim" : ls.plan_kind == WITNESS_PLAN_TRIM_HOLD ? "trim_hold" : "");
        for (int z = 0; fit && z < WIT_NZ; z++)
            fit = wit_app(j, sizeof(c->json), &n, "%s%.2f", z ? "," : "", ls.available && isfinite(ls.trims[z]) ? (double)ls.trims[z] : 0.0);
        if (fit) fit = wit_app(j, sizeof(c->json), &n, "]},");
    }
    if (!fit) {
        n = 0;
        j[0] = '\0';
        (void)wit_app(j, sizeof(c->json), &n, "%s", k_none);
    }
    /* Predicted cones per zone at the kiln's own view (dT 0): [state,bend] for guide/firing/guard, so the icon can show what the cones should look like
     * before anyone has looked. Not for a hot start (the anchoring owns that). Each piece is appended only when it fits; a prediction that does not
     * fit whole is dropped, the learned-start part stays. */
    if (w->snap.cones_frozen && !st->witness_hot_start && wit_load_inputs(w)) {
        const size_t keep = n;
        bool pfit = wit_app(j, sizeof(c->json), &n, "\"pred\":[");
        bool firstp = true;
        for (int z = 0; pfit && z < WIT_NZ; z++) {
            if (!((st->witness_placed_mask >> z) & 1u) || !w->in.z[z].active) continue;
            pfit = wit_app(j, sizeof(c->json), &n, "%s{\"zone\":%d,\"cones\":[", firstp ? "" : ",", z);
            for (int k = 0; pfit && k < WITNESS_SET_CONES; k++)
                pfit = wit_app(j, sizeof(c->json), &n, "%s[%d,%d]", k ? "," : "", (int)witness_state_from_f(w->in.z[z].f[k]), witness_bend_from_f(w->in.z[z].f[k]));
            /* WP10b: the prediction is at dT 0 (no learned or observed offset: the offset in use needs the full per-zone inference, too costly for the GET
             * path), so for a zone that has been looked at it says "uncorrected" and the page labels it so. */
            if (pfit) pfit = wit_app(j, sizeof(c->json), &n, "]%s}", ((st->witness_observed_mask >> z) & 1u) ? ",\"uncorrected\":true" : "");
            firstp = false;
        }
        if (pfit) pfit = wit_app(j, sizeof(c->json), &n, "],");
        if (!pfit) {
            n = keep;
            j[n] = '\0';
        }
    }
    c->seq = st->witness_seq;
    c->seg = st->segment_index;
    c->placed = st->witness_placed_mask;
    c->observed = st->witness_observed_mask;
    c->dwelling = st->dwelling;
    c->hot = st->witness_hot_start;
    c->pre_done = st->witness_pre_done;
    c->run_key = run_key;
    c->live_gen = live_gen;
    c->epoch = epoch;
    c->t_ms = now_ms;
    c->valid = true; /* only after a successful load */
    o = wit_extra_put(json, cap, o, c->json);
    heap_caps_free(w);
    xSemaphoreGive(s_lock);
    return o;
}

/* The hook the route registers: the placed-set parts (run identity, learned start, predicted cones), then the cone set setup would freeze. Worst case
 * run (~48 B) + wit_cache_t.json (WIT_CACHE_JSON) + cone_set_pre (~80 B) must stay inside the buffer budget that dashboard_json.h reserves for the hook. */
_Static_assert(48 + WIT_CACHE_JSON + 80 <= DASHBOARD_JSON_WITNESS_HOOK_BUDGET, "the witness hook's worst case exceeds DASHBOARD_JSON_WITNESS_HOOK_BUDGET");
static size_t wit_witness_extra(char *json, size_t cap, size_t o, const profile_exec_status_t *st)
{
    o = wit_witness_extra_placed(json, cap, o, st);
    return wit_pre_emit(json, cap, o, st, profile_executor_run_key());
}


static esp_err_t witness_dispatch(httpd_req_t *req, wit_work_t *w)
{
    wit_cache_invalidate(); /* every action may change what the learned-start offer is made of */
    char action[24];
    if (!wit_field(w, "action", action, sizeof(action))) {
        wit_fail(w, 400, "bad_request", "missing action");
        return wit_send_err(req, w);
    }
    if (strcmp(action, "setup") == 0) return wit_setup(req, w);
    if (strcmp(action, "preview") == 0) return wit_look(req, w, false);
    if (strcmp(action, "apply") == 0) return wit_look(req, w, true);
    if (strcmp(action, "learn_undo") == 0) return wit_learn_edit(req, w, true);
    if (strcmp(action, "reset_learned") == 0) return wit_learn_edit(req, w, false);
    wit_fail(w, 400, "bad_request", "unknown action");
    return wit_send_err(req, w);
}

static esp_err_t api_profile_live_witness_post_handler(httpd_req_t *req)
{
    /* A restore's commit pass owns the stores: refuse a concurrent write (409), as the other live-profile routes do. */
    if (backup_import_restore_in_flight()) {
        return system_mode_gate_http_send_refusal(req, "a backup restore or configuration change is in progress -- retry when it finishes");
    }
    wit_work_t *w = heap_caps_malloc(sizeof(*w), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!w) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"out of memory\",\"error_code\":\"oom\"}");
    }
    memset(w, 0, sizeof(*w)); /* heap_caps_malloc is unzeroed */
    w->plan_req = -1;
    esp_err_t ret;
    if (req->content_len <= 0 || req->content_len >= WIT_BODY_MAX) {
        wit_fail(w, 400, "bad_request", "body too large");
        ret = wit_send_err(req, w);
    } else {
        size_t got = 0;
        bool ok = true;
        while (got < (size_t)req->content_len) {
            int r = httpd_req_recv(req, w->body + got, (size_t)req->content_len - got);
            if (r <= 0) {
                ok = false;
                break;
            }
            got += (size_t)r;
        }
        w->body[got] = '\0';
        if (!ok) {
            heap_caps_free(w);
            return ESP_FAIL;
        }
        if (s_lock != NULL && xSemaphoreTake(s_lock, pdMS_TO_TICKS(WIT_LOCK_WAIT_MS)) != pdTRUE) {
            wit_fail(w, 409, "busy", "another cone request is in progress -- retry");
            ret = wit_send_err(req, w);
        } else {
            ret = witness_dispatch(req, w);
            if (s_lock != NULL) xSemaphoreGive(s_lock);
        }
    }
    heap_caps_free(w);
    return ret;
}

esp_err_t profiles_live_witness_http_register(httpd_handle_t server)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutexStatic(&s_lock_storage);
    dashboard_json_set_witness_extra(wit_witness_extra);
    static const httpd_uri_t witness_uri = {
        .uri = "/api/profile/live/witness", .method = HTTP_POST, .handler = api_profile_live_witness_post_handler};
    esp_err_t err = kiln_http_register(server, &witness_uri);
    if (err != ESP_OK) ESP_LOGE(TAG, "register %s failed: %s", witness_uri.uri, esp_err_to_name(err));
    return err;
}
