/* CT setup (wizard step 8) over the ct_guided_cal route: HTTP + task glue around the pure cce_ engine and the
 * ct_commission_commit.c Pico/ESP writes. Same single run slot, claims, supervision and token as the single-channel
 * guided cal (ct_guided_cal_http_internal.h).
 *
 * The engine is owned by the ct_gcal task. Handlers only read the published snapshot (portMUX) and post ONE command
 * into a mailbox; the task applies it. The published snapshot (about 1.6 KB) and the GET reply buffer are each guarded
 * by their own mutex (never a spinlock for the big copies), neither held across a link call. The durable write runs on the task in COMMIT_READY with the relays off. */

#include "ct_guided_cal_http_internal.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "ct_commission_commit.h"
#include "ct_commission_engine.h"
#include "ct_guided_cal_engine.h"
#include "ct_topology.h"
#include "http_form.h"
#include "kilnlink/kilnlink_param.h"
#include "safety_cfg_store.h"
#include "zones_config_accessors.h"
#include "zones_config_json.h"

#define TAG "ct_commission"
#define CTM_JSON_CAP 8192u

typedef enum { CMD_NONE = 0, CMD_HEAT, CMD_SKIP, CMD_AMPS, CMD_RETRY, CMD_NEXT, CMD_CONFIRM } ctm_cmd_t;

typedef struct {
    cce_snapshot_t snap;
    ctc_commit_out_t commit;      /* warnings of the commit */
    uint8_t zone_count;
    uint8_t relay_mask[CCE_MAX_ZONES];
    uint8_t fitted_mask;
    int8_t zone_ct_old[4];        /* effective committed zone_ct_channel, -1 = none */
    bool valid;                   /* a CT setup run exists (active or last) */
} ctm_pub_t;

EXT_RAM_BSS_ATTR static cce_t s_e;                 /* owned by the task while it runs */
EXT_RAM_BSS_ATTR static cce_setup_t s_setup;
EXT_RAM_BSS_ATTR static ctm_pub_t s_pub;           /* published by the task, read under ctg_mux() */
EXT_RAM_BSS_ATTR static ctm_pub_t s_get_copy;      /* GET's private copy, guarded by s_json_mtx */
EXT_RAM_BSS_ATTR static char s_json[CTM_JSON_CAP]; /* guarded by s_json_mtx */
EXT_RAM_BSS_ATTR static volatile ctm_cmd_t s_cmd;  /* mailbox, guarded by ctg_mux() */
EXT_RAM_BSS_ATTR static float s_cmd_amps;
EXT_RAM_BSS_ATTR static uint8_t s_cmd_step;
static StaticSemaphore_t s_json_mtx_buf;
static SemaphoreHandle_t s_json_mtx;
static StaticSemaphore_t s_pub_mtx_buf;
static SemaphoreHandle_t s_pub_mtx;   /* guards s_pub; held only for a memcpy */

static void pub_lock(void)
{
    if (s_pub_mtx) {
        (void)xSemaphoreTake(s_pub_mtx, portMAX_DELAY);
    }
}

static void pub_unlock(void)
{
    if (s_pub_mtx) {
        (void)xSemaphoreGive(s_pub_mtx);
    }
}

void ct_commission_http_init(void)
{
    if (!s_json_mtx) {
        s_json_mtx = xSemaphoreCreateMutexStatic(&s_json_mtx_buf);
    }
    if (!s_pub_mtx) {
        s_pub_mtx = xSemaphoreCreateMutexStatic(&s_pub_mtx_buf);
    }
}

bool ct_commission_http_wants_get(void)
{
    if (ctg_mode() != CTG_MODE_COMMISSION) {
        return false;
    }
    pub_lock();
    bool v = s_pub.valid;
    pub_unlock();
    return v;
}

bool ct_commission_http_is_cs_action(const char *act)
{
    return strncmp(act, "cs_", 3) == 0;
}

/* ---- engine hooks ---- */
static uint32_t e_now(void *c) { (void)c; return ctg_now_ms(); }
static void e_sample(void *c, float o[3]) { (void)c; ctg_sample(o); }
static bool e_energize(void *c, uint8_t m) { (void)c; return ctg_energize(m); }
static void e_off(void *c) { (void)c; ctg_off(); }
static const char *e_gate(void *c) { (void)c; return ctg_gate(); }
static bool e_old(void *c, uint8_t ch, float *a, float *z) { (void)c; return ctg_get_old(ch, a, z); }
static const cce_hooks_t E_HOOKS = {e_now, e_sample, e_energize, e_off, e_gate, e_old, NULL};

/* ---- commit hooks (ESP side) ---- */
static float c_gain(void *c, uint8_t ch) { (void)c; return safety_cfg_store_ct_cal_channel_gain(ch); }
static float c_pico_k(void *c, uint8_t ch)
{
    (void)c;
    kilnlink_param_value_t kv;
    bool pico_ok = ctg_pico_read_param((uint16_t)(0x0308u + ch), KILNLINK_PARAM_TYPE_F32, &kv);
    /* Pico unreadable: the committed ESP row, as ct_gain_write_apply falls back to it. 0 = unknown. */
    safety_cfg_param_t row;
    bool row_ok = ctg_committed_row((uint16_t)(0x0308u + ch), &row);
    return cce_pick_k_ct(pico_ok, pico_ok ? kv.f32_val : 0.0f, row_ok, row_ok ? row.value.f32_val : 0.0f);
}
static bool c_set_cal(void *c, uint8_t ch, float a, float z)
{
    (void)c;
    esp_err_t err = ESP_OK;
    return safety_cfg_store_set_ct_cal_input(ch, a, z, SAFETY_CT_CAL_SOURCE_MANUAL, NULL, NULL, &err) && err == ESP_OK;
}
static bool c_set_mask(void *c, uint8_t zone, uint8_t m) { (void)c; return zones_config_set_ct_mask_no_save(zone, m); }
static bool c_save(void *c) { (void)c; return zones_config_save_now(); }
static void c_delay(void *c, uint32_t ms) { (void)c; vTaskDelay(pdMS_TO_TICKS(ms)); }
static const ctc_commit_hooks_t C_HOOKS = {c_gain, c_pico_k, c_set_cal, c_set_mask, c_save, c_delay, NULL};

/* ---- task ---- */
static void publish(const ctc_commit_out_t *commit)
{
    static EXT_RAM_BSS_ATTR ctm_pub_t local; /* PSRAM: too large for the task stack; ctm_task, or cs_start before launch; no ISR/DMA */
    cce_snapshot(&s_e, &local.snap);
    local.zone_count = s_setup.zone_count;
    memcpy(local.relay_mask, s_setup.relay_mask, sizeof(local.relay_mask));
    local.fitted_mask = s_setup.fitted_mask;
    {
        uint8_t map[3];
        bool summed = ct_topology_committed_summed(map, NULL);
        for (unsigned z = 0; z < 4u; z++) {
            local.zone_ct_old[z] = z < 3u ? (int8_t)(summed ? 2 : map[z]) : (int8_t)-1;
        }
    }
    local.valid = true;
    pub_lock();
    if (commit) {
        local.commit = *commit;
    } else {
        local.commit = s_pub.commit;
    }
    s_pub = local;
    pub_unlock();
}

static void apply_cmd(ctm_cmd_t cmd, float amps, uint8_t step)
{
    const char *why = NULL;
    switch (cmd) {
    case CMD_HEAT: why = cce_heat(&s_e); break;
    case CMD_SKIP: why = cce_skip(&s_e); break;
    case CMD_AMPS: why = cce_submit_amps(&s_e, amps); break;
    case CMD_RETRY: why = cce_retry(&s_e, step); break;
    case CMD_NEXT: why = cce_next(&s_e); break;
    case CMD_CONFIRM: why = cce_confirm(&s_e); break;
    default: break;
    }
    if (why) {
        ESP_LOGW(TAG, "command %d refused by the engine: %s", (int)cmd, why);
    }
}

static void ctm_task(void *arg)
{
    (void)arg;
    ctg_supervise_t sv;
    memset(&sv, 0, sizeof(sv));
    char abort_reason[sizeof(s_e.reason)];
    abort_reason[0] = '\0';
    uint32_t seen_poll = ctg_last_poll_ms();
    bool committed = false;
    static EXT_RAM_BSS_ATTR ctc_commit_out_t commit_out; /* PSRAM: DRAM bss budget; task-only */
    while (true) {
        const char *ar = ctg_supervise(&sv);
        if (ar && !abort_reason[0]) {
            snprintf(abort_reason, sizeof(abort_reason), "%s", ar);
            ctg_request_cancel();
        }
        /* The browser's token poll also feeds the engine's relays-off dead-man. */
        uint32_t lp = ctg_last_poll_ms();
        if (lp != seen_poll) {
            seen_poll = lp;
            cce_poll(&s_e);
        }
        ctm_cmd_t cmd;
        float amps;
        uint8_t step;
        portENTER_CRITICAL(ctg_mux());
        cmd = s_cmd;
        amps = s_cmd_amps;
        step = s_cmd_step;
        s_cmd = CMD_NONE;
        portEXIT_CRITICAL(ctg_mux());
        apply_cmd(cmd, amps, step);
        if (ctg_cancel_requested()) {
            cce_cancel(&s_e);
        }
        ctg_view_t v;
        ctg_view_from_cce(&s_e, &v);
        ctg_view_set(&v);
        bool active = cce_tick(&s_e);
        ctg_view_from_cce(&s_e, &v);
        ctg_view_set(&v);
        if (abort_reason[0] && s_e.state == CCE_CANCELLED) {
            snprintf(s_e.reason, sizeof(s_e.reason), "%s", abort_reason);
        }
        if (s_e.state == CCE_COMMIT_READY && !committed) {
            committed = true;
            publish(NULL); /* the poll keeps seeing a live state while the write runs */
            memset(&commit_out, 0, sizeof(commit_out));
            float k_now[CCE_CHANNELS];
            for (unsigned c = 0; c < CCE_CHANNELS; c++) {
                k_now[c] = s_e.rows[c].write ? c_pico_k(NULL, (uint8_t)c) : 0.0f;
            }
            /* neither the safety processor nor the committed row has the current gain */
            if (cce_k_ct_missing(&s_e, k_now)) {
                cce_commit_result(&s_e, false, CCE_FAIL_REJECTED,
                                  "The current CT gain could not be read. Nothing was changed.");
            } else {
                (void)ctc_commit(&s_e, ctg_link(), &C_HOOKS, s_setup.zone_count, &commit_out);
            }
            active = cce_is_active(&s_e);
            publish(&commit_out);
        } else {
            publish(NULL);
        }
        if (!active) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ctg_task_exit();
}

/* ---- POST ---- */
static esp_err_t ok_reply(httpd_req_t *req)
{
    return ctg_send_json(req, NULL, "{\"ok\":true}");
}

static esp_err_t cs_start(httpd_req_t *req)
{
    ctc_cfg_in_t in;
    memset(&in, 0, sizeof(in));
    in.zone_count = zones_config_get_thermo_count();
    for (uint8_t z = 0; z < in.zone_count && z < CTC_CFG_ZONES; z++) {
        uint8_t m = 0;
        (void)zones_config_get_relay_mask(z, &m);
        in.relay_mask[z] = m;
    }
    in.summed = ct_topology_committed_summed(NULL, NULL);
    safety_cfg_param_t row;
    in.ct_installed = !ctg_committed_row(0x0109u, &row) || row.value.u8_val != 0u;
    static cce_setup_t setup;
    const char *bad = ctc_build_setup(&in, &setup);
    if (bad) {
        return ctg_refuse(req, "409 Conflict", bad);
    }
    bool refused = false;
    esp_err_t pre = ctg_start_preflight(req, &refused);
    if (refused) {
        return pre;
    }
    s_setup = setup;
    cce_init(&s_e, &E_HOOKS);
    const char *why = cce_start(&s_e, &s_setup);
    if (why) {
        ctg_start_abort();
        return ctg_refuse(req, "409 Conflict", why);
    }
    portENTER_CRITICAL(ctg_mux());
    s_cmd = CMD_NONE;
    portEXIT_CRITICAL(ctg_mux());
    pub_lock();
    memset(&s_pub, 0, sizeof(s_pub));
    pub_unlock();
    publish(NULL);
    if (!ctg_launch(ctm_task, CTG_MODE_COMMISSION)) {
        /* ctg_launch already released every claim (ctg_start_abort); the published run must not outlive them */
        pub_lock();
        memset(&s_pub, 0, sizeof(s_pub));
        pub_unlock();
        cce_init(&s_e, &E_HOOKS);
        return ctg_refuse(req, "500 Internal Server Error", "failed to start CT setup task");
    }
    char tok[48];
    snprintf(tok, sizeof(tok), "{\"ok\":true,\"token\":%lu}", (unsigned long)ctg_token());
    return ctg_send_json(req, NULL, tok);
}

static bool in_state(cce_state_t s, const cce_state_t *ok, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (s == ok[i]) {
            return true;
        }
    }
    return false;
}

static esp_err_t post_cmd(httpd_req_t *req, ctm_cmd_t cmd, float amps, uint8_t step)
{
    static const cce_state_t k_heat[] = {CCE_AWAIT_PLACE};
    static const cce_state_t k_skip[] = {CCE_AWAIT_PLACE, CCE_STEP_RESULT};
    static const cce_state_t k_amps[] = {CCE_SAMPLING_OFF, CCE_ENERGIZED, CCE_SAMPLING_ON, CCE_AWAIT_AMPS, CCE_STEP_RESULT};
    static const cce_state_t k_retry[] = {CCE_AWAIT_AMPS, CCE_STEP_RESULT, CCE_REVIEW};
    static const cce_state_t k_next[] = {CCE_STEP_RESULT};
    static const cce_state_t k_conf[] = {CCE_REVIEW};
    static EXT_RAM_BSS_ATTR ctm_pub_t snap; /* PSRAM: DRAM bss budget; HTTP handler only */
    pub_lock();
    snap = s_pub;
    pub_unlock();
    if (!ctg_busy() || !snap.valid) {
        return ctg_refuse(req, "409 Conflict", "no CT setup is running");
    }
    cce_state_t st = snap.snap.state;
    bool ok = false;
    const char *msg = "that action is not available now";
    switch (cmd) {
    case CMD_HEAT: ok = in_state(st, k_heat, 1); msg = "not waiting for the clamp meter to be placed"; break;
    case CMD_SKIP: ok = in_state(st, k_skip, 2); break;
    case CMD_AMPS: ok = in_state(st, k_amps, 5); msg = "not waiting for a current reading"; break;
    case CMD_RETRY:
        ok = in_state(st, k_retry, 3) && step < snap.snap.step_count;
        msg = "that step cannot be redone now";
        break;
    case CMD_NEXT: ok = in_state(st, k_next, 1); msg = "no step result is waiting"; break;
    case CMD_CONFIRM:
        ok = in_state(st, k_conf, 1) && !snap.snap.blocked;
        msg = snap.snap.blocked ? "the plan is blocked; fix the problem or redo a step" : "no plan is waiting for confirmation";
        break;
    default: break;
    }
    if (!ok) {
        return ctg_refuse(req, "409 Conflict", msg);
    }
    bool taken;
    portENTER_CRITICAL(ctg_mux());
    taken = s_cmd != CMD_NONE;
    if (!taken) {
        s_cmd = cmd;
        s_cmd_amps = amps;
        s_cmd_step = step;
    }
    portEXIT_CRITICAL(ctg_mux());
    if (taken) {
        return ctg_refuse(req, "409 Conflict", "the previous action is still being applied; try again");
    }
    return ok_reply(req);
}

esp_err_t ct_commission_http_post(httpd_req_t *req, const char *act, const char *body)
{
    char t[16] = {0};
    if (strcmp(act, "cs_start") == 0) {
        return cs_start(req);
    }
    if (!ctg_busy() || ctg_mode() != CTG_MODE_COMMISSION) {
        if (strcmp(act, "cs_cancel") == 0) {
            return ok_reply(req); /* nothing to cancel */
        }
        return ctg_refuse(req, "409 Conflict", "no CT setup is running");
    }
    /* Every other action needs this run's token (a second tab or page cannot steer it). A matching token is also a
     * heartbeat (the pagehide keepalive, a late button press). */
    if (http_form_find_field(body, "token", t, sizeof(t)) < 0 || !ctg_poll_with_token_value((uint32_t)strtoul(t, NULL, 10))) {
        return ctg_refuse(req, "403 Forbidden", "This CT setup belongs to another page");
    }
    if (strcmp(act, "cs_cancel") == 0) {
        ctg_request_cancel();
        return ok_reply(req);
    }
    if (strcmp(act, "cs_heat") == 0) {
        return post_cmd(req, CMD_HEAT, 0.0f, 0);
    }
    if (strcmp(act, "cs_skip") == 0) {
        return post_cmd(req, CMD_SKIP, 0.0f, 0);
    }
    if (strcmp(act, "cs_next") == 0) {
        return post_cmd(req, CMD_NEXT, 0.0f, 0);
    }
    if (strcmp(act, "cs_confirm") == 0) {
        return post_cmd(req, CMD_CONFIRM, 0.0f, 0);
    }
    if (strcmp(act, "cs_amps") == 0) {
        char *end = NULL;
        if (http_form_find_field(body, "amps", t, sizeof(t)) < 0) {
            return ctg_refuse(req, "400 Bad Request", "amps missing");
        }
        float a = strtof(t, &end);
        if (end == t || *end != '\0' || !isfinite(a) || a < CGC_I_REF_MIN_A || a > CGC_I_REF_MAX_A) {
            return ctg_refuse(req, "400 Bad Request", "amps must be a number between 0.05 and 2000");
        }
        return post_cmd(req, CMD_AMPS, a, 0);
    }
    if (strcmp(act, "cs_retry") == 0) {
        char *end = NULL;
        if (http_form_find_field(body, "step", t, sizeof(t)) < 0) {
            return ctg_refuse(req, "400 Bad Request", "step missing");
        }
        long v = strtol(t, &end, 10);
        if (end == t || *end != '\0' || v < 0 || v >= (long)CCE_MAX_STEPS) {
            return ctg_refuse(req, "400 Bad Request", "step out of range");
        }
        return post_cmd(req, CMD_RETRY, 0.0f, (uint8_t)v);
    }
    return ctg_refuse(req, "400 Bad Request", "unknown action");
}

/* ---- GET ---- */
typedef struct {
    char *b;
    size_t cap, len;
    bool ovf;
} jb_t;

static void jp(jb_t *j, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void jp(jb_t *j, const char *fmt, ...)
{
    if (j->ovf) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(j->b + j->len, j->cap - j->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= j->cap - j->len) {
        j->ovf = true;
        return;
    }
    j->len += (size_t)n;
}

static void jnum(jb_t *j, float v, int dec)
{
    if (isfinite(v)) {
        jp(j, "%.*f", dec, (double)v);
    } else {
        jp(j, "null");
    }
}

static void jstr(jb_t *j, const char *s)
{
    char esc[256];
    ctg_json_escape(esc, sizeof(esc), s);
    jp(j, "\"%s\"", esc);
}

static void jarr3(jb_t *j, const float v[3], int dec)
{
    jp(j, "[");
    for (int i = 0; i < 3; i++) {
        jp(j, i ? "," : "");
        jnum(j, v[i], dec);
    }
    jp(j, "]");
}

static void relay_label(char *out, size_t cap, uint8_t relay)
{
    char k[16];
    zones_config_json_relay_label((uint8_t)(relay + 1u), k, sizeof(k));
    snprintf(out, cap, "Relay %u (%s)", (unsigned)relay + 1u, k); /* 1-based, as the zones page numbers relays */
}

static bool committed_map(uint8_t ch, int *out)
{
    safety_cfg_param_t row;
    if (!ctg_committed_row((uint16_t)(0x0106u + ch), &row) || row.value.u8_val > 3u) {
        return false;
    }
    *out = (int)row.value.u8_val;
    return true;
}

static void build_json(jb_t *j, const ctm_pub_t *p, const float live_mv[3], const float live_a[3], bool own)
{
    const cce_snapshot_t *s = &p->snap;
    jp(j, "{\"ok\":true,\"mode\":\"commission\",\"state\":\"%s\",\"reason\":", cce_state_name(s->state));
    jstr(j, s->reason);
    jp(j, ",\"fail_kind\":\"%s\",\"step\":%u,\"step_count\":%u,\"relays_on\":%s,\"on_left_s\":%u,\"wait_left_s\":%u,",
       s->fail_kind == CCE_FAIL_REJECTED ? "rejected" : s->fail_kind == CCE_FAIL_UNCONFIRMED ? "unconfirmed" : "",
       (unsigned)s->step_idx, (unsigned)s->step_count, s->relays_on ? "true" : "false",
       (unsigned)((s->on_left_ms + 999u) / 1000u),
       (unsigned)(((s->state == CCE_AWAIT_PLACE ? s->place_left_ms : s->wait_left_ms) + 999u) / 1000u));
    jp(j, "\"own\":%s,\"amps_pending\":", own ? "true" : "false");
    jnum(j, s->have_amps_pending ? s->amps_pending : NAN, 3);
    jp(j, ",\"zone_ct_old\":[%d,%d,%d,%d],", (int)p->zone_ct_old[0], (int)p->zone_ct_old[1], (int)p->zone_ct_old[2],
       (int)p->zone_ct_old[3]);
    jp(j, "\"topology\":\"%s\",\"fitted_mask\":%u,\"zero_mv\":", s->summed ? "summed" : "per_zone",
       (unsigned)p->fitted_mask);
    jarr3(j, s->zero_mv, 2);
    jp(j, ",\"live_mv\":");
    jarr3(j, live_mv, 2);
    jp(j, ",\"live_a\":");
    jarr3(j, live_a, 3);
    jp(j, ",\"steps\":[");
    for (unsigned i = 0; i < s->step_count && i < CCE_MAX_STEPS; i++) {
        const cce_step_t *st = &s->steps[i];
        char zn[40] = {0};
        char rl[40];
        if (!zones_config_get_name(st->zone, zn, sizeof(zn)) || !zn[0]) {
            snprintf(zn, sizeof(zn), "Zone %u", (unsigned)st->zone + 1u);
        }
        relay_label(rl, sizeof(rl), st->relay);
        float old_a = st->have_a_fs_old ? st->a_fs_old : NAN;
        jp(j, "%s{\"zone\":%u,\"zone_name\":", i ? "," : "", (unsigned)st->zone + 1u);
        jstr(j, zn);
        jp(j, ",\"relay\":%u,\"relay_label\":", (unsigned)st->relay);
        jstr(j, rl);
        jp(j, ",\"status\":\"%s\",\"ch\":%d,\"rise_mv\":", cce_step_status_name(st->status),
           st->ch == CCE_NO_CH ? -1 : (int)st->ch);
        jarr3(j, st->rise_mv, 2);
        jp(j, ",\"i_ref_a\":");
        jnum(j, st->have_amps ? st->i_ref_a : NAN, 3);
        jp(j, ",\"a_fs\":");
        jnum(j, st->have_a_fs ? st->a_fs : NAN, 3);
        jp(j, ",\"a_fs_old\":");
        jnum(j, old_a, 3);
        jp(j, ",\"note\":");
        jstr(j, st->why);
        jp(j, "}");
    }
    jp(j, "],\"unheated\":[");
    {
        bool first = true;
        for (unsigned z = 0; z < p->zone_count && z < CCE_MAX_ZONES; z++) {
            if (p->relay_mask[z] == 0u) {
                char zn[40] = {0};
                if (!zones_config_get_name((uint8_t)z, zn, sizeof(zn)) || !zn[0]) {
                    snprintf(zn, sizeof(zn), "Zone %u", z + 1u);
                }
                jp(j, "%s{\"zone\":%u,\"zone_name\":", first ? "" : ",", z + 1u);
                jstr(j, zn);
                jp(j, ",\"why\":\"no relay assigned\"}");
                first = false;
            }
        }
    }
    jp(j, "],\"review\":[");
    bool show_review = s->state == CCE_REVIEW || s->state == CCE_SETTLING || s->state == CCE_COMMIT_READY ||
                       s->state == CCE_DONE || ((s->state == CCE_FAILED) && s->step_count > 0u);
    if (show_review) {
        bool first = true;
        for (unsigned c = 0; c < CCE_CHANNELS; c++) {
            const cce_row_t *r = &s->rows[c];
            int map_old = -1;
            (void)committed_map((uint8_t)c, &map_old);
            char zones[112] = {0}, relays[96] = {0};
            size_t zo = 0, ro = 0;
            for (unsigned z = 0; z < CCE_MAX_ZONES; z++) {
                if (r->zones_mask & (1u << z)) {
                    char zn[24] = {0};
                    if (!zones_config_get_name((uint8_t)z, zn, sizeof(zn)) || !zn[0]) {
                        snprintf(zn, sizeof(zn), "Zone %u", z + 1u);
                    }
                    zo += (size_t)snprintf(zones + zo, sizeof(zones) - zo, "%s%u %s", zo ? ", " : "", z + 1u, zn);
                    if (zo >= sizeof(zones)) {
                        zo = sizeof(zones) - 1u;
                    }
                }
            }
            for (unsigned b = 0; b < 4; b++) {
                if (r->relays_mask & (1u << b)) {
                    char rl[40];
                    relay_label(rl, sizeof(rl), (uint8_t)b);
                    ro += (size_t)snprintf(relays + ro, sizeof(relays) - ro, "%s%s", ro ? ", " : "", rl);
                }
            }
            float pct = NAN;
            if (r->write && r->have_old && r->a_fs_old > 0.0f) {
                pct = (r->a_fs_new - r->a_fs_old) / r->a_fs_old * 100.0f;
            }
            jp(j, "%s{\"ch\":%u,\"map_old\":%d,\"map_new\":%u,\"a_fs_old\":", first ? "" : ",", c, map_old,
               (unsigned)r->map_slot);
            first = false;
            jnum(j, r->have_old ? r->a_fs_old : NAN, 3);
            jp(j, ",\"a_fs_new\":");
            jnum(j, r->write ? r->a_fs_new : NAN, 3);
            jp(j, ",\"zero_old\":");
            jnum(j, r->have_old ? r->zero_old : NAN, 2);
            jp(j, ",\"zero_new\":");
            jnum(j, r->write ? r->zero_new : NAN, 2);
            jp(j, ",\"change_pct\":");
            jnum(j, pct, 1);
            jp(j, ",\"write\":%s,\"zones\":", r->write ? "true" : "false");
            jstr(j, zones);
            jp(j, ",\"relays\":");
            jstr(j, relays);
            jp(j, "}");
        }
    }
    jp(j, "],\"zone_ct_new\":[");
    for (unsigned z = 0; z < CCE_MAX_ZONES; z++) {
        jp(j, "%s%d", z ? "," : "", s->zone_ct_new[z] == CCE_NO_CH ? -1 : (int)s->zone_ct_new[z]);
    }
    jp(j, "],\"blocked\":%s,\"block_reason\":", s->blocked ? "true" : "false");
    jstr(j, s->block_reason);
    jp(j, ",\"warnings\":[");
    for (unsigned i = 0; i < p->commit.n_warn && i < CTC_MAX_WARN; i++) {
        jp(j, i ? "," : "");
        jstr(j, p->commit.warnings[i]);
    }
    if (safety_cfg_write_ct_staged_latched()) {
        bool listed = false;
        for (unsigned i = 0; i < p->commit.n_warn && i < CTC_MAX_WARN; i++) {
            listed = listed || strcmp(p->commit.warnings[i], safety_cfg_write_ct_staged_latch_text()) == 0;
        }
        if (!listed) {
            jp(j, p->commit.n_warn ? "," : "");
            jstr(j, safety_cfg_write_ct_staged_latch_text());
        }
    }
    jp(j, "]}");
}

esp_err_t ct_commission_http_get(httpd_req_t *req)
{
    bool own = ctg_poll_with_token_query(req);
    if (!s_json_mtx || xSemaphoreTake(s_json_mtx, pdMS_TO_TICKS(2000)) != pdTRUE) {
        return ctg_refuse(req, "503 Service Unavailable", "status busy; try again");
    }
    pub_lock();
    s_get_copy = s_pub;
    pub_unlock();
    float live_mv[3], live_a[3];
    ctg_sample(live_mv);
    safety_link_status_t st;
    memset(&st, 0, sizeof(st));
    bool have = ctg_link() && safety_link_get_status(ctg_link(), &st) == ESP_OK && st.power_counts_valid;
    for (int i = 0; i < 3; i++) {
        live_a[i] = have && isfinite(st.current_a[i]) ? st.current_a[i] : NAN;
    }
    jb_t j = {s_json, CTM_JSON_CAP, 0, false};
    build_json(&j, &s_get_copy, live_mv, live_a, own);
    esp_err_t err;
    if (j.ovf) {
        err = ctg_refuse(req, "500 Internal Server Error", "status reply too large");
    } else {
        err = ctg_send_json(req, NULL, s_json);
    }
    xSemaphoreGive(s_json_mtx);
    return err;
}
