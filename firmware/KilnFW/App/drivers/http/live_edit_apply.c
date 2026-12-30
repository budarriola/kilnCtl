#include "live_edit_apply.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "../common/unit_text.h" /* UT_ABS/UT_DELTA: the range in the user's unit */
#include "live_profile.h"
#include "profile_executor.h"
#include "profile_trim_zones.h"
#include "profiles_builtin.h"
#include "persist_scratch.h"
#include "profiles_http.h"
#include "profiles_http_internal.h" /* PROFILE_* bounds, profiles_validate_candidate() --
                                      * the same ones profiles_live_http.c uses.
                                      * Cross-directory include is the existing
                                      * convention (live_profile.c does the same). */

/* Transient profile_t buffers go to PSRAM, same as profiles_live_http.c's own
 * transient buffers: nothing here needs internal RAM, and a profile_t is ~424 B
 * the LVGL task stack should not carry. */
static profile_t *alloc_profile(void)
{
    return persist_scratch_alloc(sizeof(profile_t)); /* RW-04: counted fallback */
}

static bool get_origin_reference(uint8_t origin_id, bool origin_is_builtin, profile_t *out)
{
    /* WP7b (WP5b hand-off): the window reference and the fork source are the executor's RUNNING copy (a mid-run re-save of the stored
     * slot, or a witness trim written into the working copy, makes the stored profile stale). The run's own start-time trim drop is
     * already applied to it. The stored profile is the fallback only when no run holds a copy (host tests, a race with the end of
     * the run). */
    if (profile_executor_get_running_profile(out, origin_id)) return true;
    bool ok = origin_is_builtin ? profiles_builtin_get(origin_id, out) : profiles_http_get(origin_id, out);
    if (ok) {
        (void)profile_trims_drop_invalid_now(out, NULL, NULL); /* WP5a M2b: same drop rule as the run start */
    }
    return ok;
}

live_edit_seg_phase_t live_edit_seg_phase(uint8_t seg, uint8_t running_seg)
{
    if (seg < running_seg) {
        return LIVE_EDIT_SEG_FINISHED;
    }
    return seg == running_seg ? LIVE_EDIT_SEG_RUNNING : LIVE_EDIT_SEG_UPCOMING;
}

bool live_edit_seg_editable(const profile_t *p, uint8_t seg, uint8_t running_seg)
{
    if (!p || seg >= p->segment_count || seg >= PROFILE_MAX_SEGMENTS) {
        return false;
    }
    if (live_edit_seg_phase(seg, running_seg) == LIVE_EDIT_SEG_FINISHED) {
        return false;
    }
    return p->segments[seg].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

bool live_edit_step(profile_t *p, uint8_t seg, uint8_t running_seg, live_edit_field_t field, int dir)
{
    if (!live_edit_seg_editable(p, seg, running_seg)) {
        return false;
    }
    profile_segment_t *s = &p->segments[seg];
    bool up = dir > 0;
    switch (field) {
    case LIVE_EDIT_FIELD_TARGET: {
        float before = s->target_c;
        const bool had_trims = profile_has_trims(p);
        const uint8_t ref_seg = p->trim_seg;
        const float ref_target = (ref_seg < p->segment_count && ref_seg < PROFILE_MAX_SEGMENTS)
                                     ? p->segments[ref_seg].target_c : 0.0f;
        float v = before + (up ? LIVE_EDIT_TARGET_STEP_C : -LIVE_EDIT_TARGET_STEP_C);
        s->target_c = clampf(v, PROFILE_TARGET_C_MIN, PROFILE_TARGET_C_MAX);
        /* WP5b, Q1 (a): a target step that moves the peak (index, or the peak segment's own target by more than 0.5 C) clears the trims (the LCD says nothing; the web
         * answer carries trims_cleared). Every other field leaves the trims byte for byte. */
        if (had_trims && profile_trims_peak_moved(p, ref_seg, ref_target)) {
            (void)profile_trims_carry(p, NULL, true);
        }
        return s->target_c != before;
    }
    case LIVE_EDIT_FIELD_RAMP: {
        float before = s->ramp_c_per_hr;
        float v = before + (up ? LIVE_EDIT_RAMP_STEP_C_HR : -LIVE_EDIT_RAMP_STEP_C_HR);
        s->ramp_c_per_hr = clampf(v, PROFILE_RAMP_C_PER_HR_MIN, PROFILE_RAMP_C_PER_HR_MAX);
        return s->ramp_c_per_hr != before;
    }
    case LIVE_EDIT_FIELD_DWELL: {
        uint32_t before = s->dwell_min;
        uint32_t v;
        if (up) {
            v = before + LIVE_EDIT_DWELL_STEP_MIN;
            if (v > PROFILE_DWELL_MIN_MAX) {
                v = PROFILE_DWELL_MIN_MAX;
            }
        } else {
            v = before > LIVE_EDIT_DWELL_STEP_MIN ? before - LIVE_EDIT_DWELL_STEP_MIN : 0u;
            if (v > PROFILE_DWELL_MIN_MAX) {
                v = PROFILE_DWELL_MIN_MAX;
            }
        }
        s->dwell_min = v;
        return v != before;
    }
    default:
        return false;
    }
}

bool live_edit_fields_in_range(const profile_t *p, char *err, size_t err_cap)
{
    if (!p || p->segment_count > PROFILE_MAX_SEGMENTS) {
        snprintf(err, err_cap, "segment count out of range");
        return false;
    }
    for (uint8_t i = 0; i < p->segment_count; i++) {
        const profile_segment_t *s = &p->segments[i];
        if (s->dwell_min > PROFILE_DWELL_MIN_MAX) {
            snprintf(err, err_cap, "segment %u: hold time must be between 0 and 1440 min", (unsigned)(i + 1));
            return false;
        }
        if (s->seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) {
            continue;
        }
        /* Written as !(in range) so a NaN is out of range too, same as the parser. */
        if (!(s->target_c >= PROFILE_TARGET_C_MIN && s->target_c <= PROFILE_TARGET_C_MAX)) {
            snprintf(err, err_cap, "segment %u: target temperature must be between %.0f" UT_ABS " and %.0f" UT_ABS, (unsigned)(i + 1),
                     (double)PROFILE_TARGET_C_MIN, (double)PROFILE_TARGET_C_MAX);
            return false;
        }
        if (!(s->ramp_c_per_hr >= PROFILE_RAMP_C_PER_HR_MIN && s->ramp_c_per_hr <= PROFILE_RAMP_C_PER_HR_MAX)) {
            snprintf(err, err_cap, "segment %u: ramp rate must be between %.0f" UT_DELTA "/hr and %.0f" UT_DELTA "/hr", (unsigned)(i + 1),
                     (double)PROFILE_RAMP_C_PER_HR_MIN, (double)PROFILE_RAMP_C_PER_HR_MAX);
            return false;
        }
    }
    /* WP5b: the two v5 fields -- finite, +-25 C, 0.5 C steps; a trim_seg that is not the peak is HARD's call. */
    uint8_t bad_zone = 0;
    profile_trim_verdict_t tv = profile_trims_check_values(p, &bad_zone);
    if (tv != PROFILE_TRIM_OK) {
        snprintf(err, err_cap, "zone %u trim %s", (unsigned)bad_zone + 1u, profile_trim_verdict_text(tv));
        return false;
    }
    return true;
}

bool live_edit_load(profile_t *out, live_edit_ctx_t *ctx)
{
    if (!out || !ctx) {
        return false;
    }
    profile_executor_live_status_t st;
    profile_executor_get_live_status(&st);
    if (!st.active) {
        return false;
    }
    /* Generation read BEFORE the content, so a save that lands between the two
     * reads makes the page's first Apply refuse rather than overwrite it. */
    ctx->generation = live_profile_generation();
    ctx->origin_id = st.profile_id;
    ctx->running_seg = st.segment_index;

    if (live_profile_has_pending_for_origin(st.profile_id) &&
        live_profile_load_working_for_origin(st.profile_id, out) == LIVE_PROFILE_LOAD_OK) {
        return true;
    }
    return get_origin_reference(st.profile_id, st.profile_id >= PROFILES_MAX_COUNT, out);
}

bool live_edit_apply(const profile_t *candidate, live_edit_ctx_t *ctx, char *err, size_t err_cap)
{
    if (!candidate || !ctx || !err || err_cap == 0) {
        return false;
    }
    err[0] = '\0';

    profile_executor_live_status_t st;
    profile_executor_get_live_status(&st);
    if (!st.active) {
        snprintf(err, err_cap, "no active firing");
        return false;
    }
    if (st.profile_id != ctx->origin_id) {
        snprintf(err, err_cap, "a different firing is running -- reopen");
        return false;
    }
    if (live_profile_generation() != ctx->generation) {
        snprintf(err, err_cap, "edited elsewhere -- reopen to reload");
        return false;
    }

    /* 1. The parser's ranges (the HTTP route gets these from
     *    profiles_parse_profile_fields(); the LCD has no form to parse). */
    if (!live_edit_fields_in_range(candidate, err, err_cap)) {
        return false;
    }
    /* 2. Same bounds validator, same mode, as the HTTP accept route. */
    if (!profiles_validate_candidate(candidate, PROFILE_VALIDATE_HARD, NULL, 0, err, err_cap)) {
        if (!err[0]) {
            snprintf(err, err_cap, "invalid");
        }
        return false;
    }

    /* 3. Window check against the same origin reference the HTTP route uses.
     * origin_is_builtin defaults to the same id-range test the HTTP fork
     * route (profiles_live_http.c) uses, and is overridden from the
     * persisted live_edit_v1 record ONLY when that record actually belongs
     * to THIS origin -- live_profile_load_record() returns whatever record
     * is on flash with no origin filtering of its own, so a stale record
     * left behind by a different profile's edit (e.g. after a discard that
     * predates this firing) must never be allowed to steer this firing's
     * fork/window-check decision. */
    bool origin_is_builtin = (st.profile_id >= PROFILES_MAX_COUNT);
    live_edit_record_t rec;
    if (live_profile_load_record(&rec) && rec.origin_id == st.profile_id) {
        origin_is_builtin = rec.origin_is_builtin;
    }
    profile_t *origin = alloc_profile();
    if (!origin) {
        snprintf(err, err_cap, "out of memory");
        return false;
    }
    bool have_origin = get_origin_reference(st.profile_id, origin_is_builtin, origin);
    if (have_origin && live_edit_check_window(origin, candidate, st.segment_index, err, err_cap)) {
        heap_caps_free(origin);
        if (!err[0]) {
            snprintf(err, err_cap, "window violation");
        }
        return false;
    }

    uint32_t expect_gen = ctx->generation; /* our own fork below bumps it; re-based after a successful fork */
    /* 4. Fork only now, with every check passed -- same inputs as the fork
     *    route (origin name: slot name, or the builtin's code). */
    if (!live_profile_has_pending_for_origin(st.profile_id)) {
        if (!have_origin) {
            heap_caps_free(origin);
            snprintf(err, err_cap, "origin profile not readable");
            return false;
        }
        char origin_name[PROFILE_NAME_MAX_LEN + 1] = {0};
        if (origin_is_builtin) {
            const builtin_profile_t *bp = profiles_builtin_entry(st.profile_id);
            if (bp) {
                strncpy(origin_name, bp->code, sizeof(origin_name) - 1);
            }
        } else {
            strncpy(origin_name, origin->name, sizeof(origin_name) - 1);
        }
        profile_t *fork_out = alloc_profile();
        uint32_t fork_gen = 0;
        bool did_fork = false;
        bool forked = fork_out && live_profile_fork_gen(st.profile_id, origin_is_builtin, origin_name, origin,
                                                         fork_out, &rec, &fork_gen, &did_fork, err, err_cap);
        const bool fork_alloc_ok = (fork_out != NULL); /* LU-03: never read fork_out after the free */
        if (fork_out) {
            heap_caps_free(fork_out);
        }
        if (!forked) {
            heap_caps_free(origin);
            if (!err[0]) {
                snprintf(err, err_cap, fork_alloc_ok ? "fork failed" : "out of memory");
            }
            return false;
        }
        /* Generation our own fork save produced (read under the save lock). If the fork turned out
         * idempotent (a web fork landed first) we keep the page's generation, so the compare-and-save
         * below refuses stale. Never a fresh unlocked read. */
        if (did_fork) {
            expect_gen = fork_gen;
        }
    }
    heap_caps_free(origin);

    /* 5. Save -- bumps live_profile_generation(), which the executor polls
     *    (reload_live_profile_if_changed()), exactly as a web save does. */
    uint32_t saved_gen = 0;
    live_save_result_t sr = live_profile_save_working_if_gen(candidate, true, expect_gen, &saved_gen, err, err_cap);
    if (sr == LIVE_SAVE_STALE) {
        snprintf(err, err_cap, "edited elsewhere -- reopen to reload");
        return false;
    }
    if (sr != LIVE_SAVE_OK) {
        if (!err[0]) {
            snprintf(err, err_cap, "save failed");
        }
        return false;
    }
    ctx->generation = saved_gen;
    ctx->running_seg = st.segment_index;
    return true;
}

void live_edit_poll(const live_edit_ctx_t *ctx, uint32_t applied_generation, live_edit_poll_t *out)
{
    memset(out, 0, sizeof(*out));
    profile_executor_live_status_t st;
    profile_executor_get_live_status(&st);
    if (!st.active) {
        out->state = LIVE_EDIT_POLL_ENDED;
        return;
    }
    out->running_seg = st.segment_index;
    if (st.profile_id != ctx->origin_id) {
        out->state = LIVE_EDIT_POLL_OTHER_FIRING;
        return;
    }
    out->state = (live_profile_generation() != ctx->generation) ? LIVE_EDIT_POLL_EDITED_ELSEWHERE
                                                                : LIVE_EDIT_POLL_OK;
    if (applied_generation != 0 && st.has_refusal && st.refusal_generation == applied_generation) {
        out->refused = true;
        snprintf(out->refusal_msg, sizeof(out->refusal_msg), "%s", st.refusal_err_msg);
    }
}
