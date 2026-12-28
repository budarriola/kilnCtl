/* Stand-ins for the profile store, the live edit of a running firing and the "keep this edit?" decision. The profile
 * store is a small in-memory list of invented profiles; saves and deletes only change that list. */
#include <stdio.h>
#include <string.h>
#include "scenario.h"
#include "profiles_store.h"
#include "profiles_http.h"
#include "profiles_live_http.h"
#include "live_edit_apply.h"
#include "live_profile.h"
#include "profile_executor.h"

static profile_t s_prof[PROFILES_MAX_COUNT];
static bool s_used[PROFILES_MAX_COUNT];
static uint32_t s_rev[PROFILES_MAX_COUNT];
static bool s_inited;

static void put(int id, const char *name, int n, const float *tg, const float *rr, const int *dw)
{
    profile_t *p = &s_prof[id];
    memset(p, 0, sizeof(*p));
    snprintf(p->name, sizeof(p->name), "%s", name);
    p->zone_mask = 0x07; p->segment_count = (uint8_t)n;
    for (int i = 0; i < n; i++) { p->segments[i].target_c = tg[i]; p->segments[i].ramp_c_per_hr = rr[i]; p->segments[i].dwell_min = (uint32_t)dw[i]; }
    s_used[id] = true; s_rev[id] = 1;
}
static void init(void)
{
    if (s_inited) return;
    s_inited = true;
    const float t1[] = {600, 1000, 1222}; const float r1[] = {200, 150, 60}; const int d1[] = {0, 10, 15};
    put(0, "Cone 6 glaze", 3, t1, r1, d1);
    const float t2[] = {120, 600, 1060}; const float r2[] = {60, 150, 120}; const int d2[] = {60, 0, 20};
    put(1, "Bisque", 3, t2, r2, d2);
    const float t3[] = {500, 950}; const float r3[] = {100, 80}; const int d3[] = {0, 30};
    put(2, "Slow test", 2, t3, r3, d3);
}
bool profiles_http_get(uint8_t id, profile_t *out) { init(); if (id >= PROFILES_MAX_COUNT || !s_used[id]) return false; if (out) *out = s_prof[id]; return true; }
uint32_t profiles_http_slot_rev(uint8_t id) { init(); return id < PROFILES_MAX_COUNT ? s_rev[id] : 0; }
bool profiles_http_delete(uint8_t id) { init(); if (id >= PROFILES_MAX_COUNT || !s_used[id]) return false; s_used[id] = false; return true; }
bool profiles_http_save_expect_rev(uint8_t requested_id, const profile_t *c, uint32_t expected_rev, uint8_t *out_id, uint8_t *out_warning_count, char *err_msg, size_t err_cap)
{
    (void)expected_rev; (void)err_msg; (void)err_cap; init();
    int id = requested_id;
    if (id >= PROFILES_MAX_COUNT || id < 0 || !s_used[id]) { id = -1; for (int i = 0; i < PROFILES_MAX_COUNT; i++) if (!s_used[i]) { id = i; break; } }
    if (id < 0) return false;
    s_prof[id] = *c; s_used[id] = true; s_rev[id]++;
    if (out_id) *out_id = (uint8_t)id;
    if (out_warning_count) *out_warning_count = 0;
    return true;
}
void profiles_http_get_bounds(float *tmin, float *tmax, float *rmin, float *rmax, uint32_t *dmax)
{
    if (tmin) *tmin = 20.0f; if (tmax) *tmax = 1350.0f; if (rmin) *rmin = 1.0f; if (rmax) *rmax = 600.0f; if (dmax) *dmax = 1440u;
}

/* ---- live edit of the running firing ---- */
live_edit_seg_phase_t live_edit_seg_phase(uint8_t seg, uint8_t running)
{ return seg < running ? LIVE_EDIT_SEG_FINISHED : (seg == running ? LIVE_EDIT_SEG_RUNNING : LIVE_EDIT_SEG_UPCOMING); }
bool live_edit_seg_editable(const profile_t *p, uint8_t seg, uint8_t running) { return seg < p->segment_count && seg >= running; }
bool live_edit_step(profile_t *p, uint8_t seg, uint8_t running, live_edit_field_t f, int dir)
{
    if (!live_edit_seg_editable(p, seg, running)) return false;
    profile_segment_t *s = &p->segments[seg];
    if (f == LIVE_EDIT_FIELD_TARGET) s->target_c += (float)dir * LIVE_EDIT_TARGET_STEP_C;
    else if (f == LIVE_EDIT_FIELD_RAMP) { s->ramp_c_per_hr += (float)dir * LIVE_EDIT_RAMP_STEP_C_HR; if (s->ramp_c_per_hr < 0) s->ramp_c_per_hr = 0; }
    else { int64_t d = (int64_t)s->dwell_min + (int64_t)dir * (int64_t)LIVE_EDIT_DWELL_STEP_MIN; s->dwell_min = d < 0 ? 0u : (uint32_t)d; }
    return true;
}
bool live_edit_load(profile_t *out, live_edit_ctx_t *ctx)
{
    init();
    if (g_sc.state == SC_IDLE) return false;
    *out = s_prof[0];
    snprintf(out->name, sizeof(out->name), "%s", g_sc.profile);
    ctx->origin_id = 0; ctx->running_seg = (uint8_t)(g_sc.segment > 0 ? g_sc.segment - 1 : 0); ctx->generation = 1;
    return true;
}
bool live_edit_apply(const profile_t *c, live_edit_ctx_t *ctx, char *err, size_t cap) { (void)c; (void)err; (void)cap; ctx->generation++; return true; }
void live_edit_poll(const live_edit_ctx_t *ctx, uint32_t gen, live_edit_poll_t *out)
{
    (void)gen; memset(out, 0, sizeof(*out)); out->state = LIVE_EDIT_POLL_OK; out->running_seg = ctx->running_seg;
}
uint32_t live_profile_generation(void) { return 1; }
bool live_profile_load_record(live_edit_record_t *out) { memset(out, 0, sizeof(*out)); return false; }
void profiles_live_decide_status(profiles_live_decide_status_t *out) { memset(out, 0, sizeof(*out)); }
bool profiles_live_decide_default_name(const profiles_live_decide_status_t *st, char *out, size_t cap) { (void)st; snprintf(out, cap, "Edited copy"); return true; }
profiles_live_decide_result_t profiles_live_decide_apply(live_edit_decision_kind_t k, const char *n, bool confirm, uint8_t *out_id, char *err, size_t cap)
{ (void)k; (void)n; (void)confirm; (void)err; (void)cap; if (out_id) *out_id = 0; return LIVE_DECIDE_NOTHING_PENDING; }
