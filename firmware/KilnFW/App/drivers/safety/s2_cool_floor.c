#include "s2_cool_floor.h"

#include <math.h>

/* .bss only (no initialisers): .dram0.data has almost no headroom. */
static float s_frame_c[S2_COOL_MAX_ZONES]; /* this frame's valid readings (NAN = none) */
static float s_min_c[S2_COOL_MAX_ZONES];   /* per-zone trailing minimum while active (NAN = no valid frame yet) */
static bool s_active;                      /* a floor is being tracked */
static bool s_latched;                     /* a heating segment cleared the floor: no arming until re-converged or the target falls */
static bool s_noarm;                       /* the rise-drop fired: no arming until the reading re-converges */
static float s_arm_hot_c;                  /* hottest reading when the floor armed (seed for a zone that was out of sight) */
static uint32_t s_prev_elapsed_s;          /* run elapsed time at the last frame; going backwards = a new run */
static float s_min_tgt_c;                  /* minimum live target while active */
static float s_latch_tgt_c;                /* maximum live target while latched */

static void clear_zone_minima(void)
{
    for (unsigned i = 0; i < S2_COOL_MAX_ZONES; i++) {
        s_min_c[i] = NAN;
    }
}

void s2_cool_floor_reset(void)
{
    s_active = false;
    s_latched = false;
    s_noarm = false;
    s_arm_hot_c = 0.0f;
    s_prev_elapsed_s = 0;
    s_min_tgt_c = 0.0f;
    s_latch_tgt_c = 0.0f;
    clear_zone_minima();
    for (unsigned i = 0; i < S2_COOL_MAX_ZONES; i++) {
        s_frame_c[i] = NAN;
    }
}

void s2_cool_floor_begin_frame(void)
{
    for (unsigned i = 0; i < S2_COOL_MAX_ZONES; i++) {
        s_frame_c[i] = NAN;
    }
}

void s2_cool_floor_note(uint8_t zone, float reading_c)
{
    if (zone < S2_COOL_MAX_ZONES && isfinite(reading_c)) {
        s_frame_c[zone] = reading_c;
    }
}

float s2_cool_floor_update(bool run_active, uint32_t run_elapsed_s, float target_c, float cap_c, float rise_drop_c)
{
    if (!run_active || !isfinite(target_c)) {
        s2_cool_floor_reset();
        return NAN;
    }
    if (run_elapsed_s < s_prev_elapsed_s) {
        /* the elapsed time went backwards: a different run (stop + start inside one poll), nothing carries over. s_frame_c is this frame's, keep it. */
        float keep[S2_COOL_MAX_ZONES];
        for (unsigned i = 0; i < S2_COOL_MAX_ZONES; i++) {
            keep[i] = s_frame_c[i];
        }
        s2_cool_floor_reset();
        for (unsigned i = 0; i < S2_COOL_MAX_ZONES; i++) {
            s_frame_c[i] = keep[i];
        }
    }
    s_prev_elapsed_s = run_elapsed_s;
    float hottest_c = NAN;
    for (unsigned i = 0; i < S2_COOL_MAX_ZONES; i++) {
        if (isfinite(s_frame_c[i]) && (!isfinite(hottest_c) || s_frame_c[i] > hottest_c)) {
            hottest_c = s_frame_c[i];
        }
    }
    const bool hot_ok = isfinite(hottest_c);
    const bool converged = hot_ok && hottest_c <= target_c + S2_COOL_HALF_C;
    if (converged) {
        s_noarm = false; /* the reading re-converged: arming allowed again */
    }
    if (s_latched) {
        if (target_c > s_latch_tgt_c) {
            s_latch_tgt_c = target_c;
        }
        if (converged || target_c < s_latch_tgt_c - S2_COOL_RISE_CLEAR_C) {
            s_latched = false;
        }
    }
    if (s_active) {
        if (target_c > s_min_tgt_c + S2_COOL_RISE_CLEAR_C) {
            s_active = false;
            s_latched = true;
            s_latch_tgt_c = target_c;
        } else if (converged) {
            s_active = false;
        } else {
            for (unsigned i = 0; i < S2_COOL_MAX_ZONES; i++) {
                if (!isfinite(s_frame_c[i])) {
                    continue;
                }
                if (!isfinite(s_min_c[i])) {
                    /* first valid reading of a zone that was never seen before arming: it cannot have been below the hottest then */
                    s_min_c[i] = s_frame_c[i] < s_arm_hot_c ? s_frame_c[i] : s_arm_hot_c;
                } else if (s_frame_c[i] < s_min_c[i]) {
                    s_min_c[i] = s_frame_c[i];
                }
            }
            if (target_c < s_min_tgt_c) {
                s_min_tgt_c = target_c;
            }
        }
    } else if (!s_latched && !s_noarm && hot_ok && target_c < hottest_c - S2_COOL_HALF_C) {
        s_active = true;
        s_min_tgt_c = target_c;
        s_arm_hot_c = hottest_c;
        for (unsigned i = 0; i < S2_COOL_MAX_ZONES; i++) {
            s_min_c[i] = s_frame_c[i]; /* NAN for a zone without a valid reading: seeded at its first valid frame below */
        }
    }
    if (!s_active) {
        return NAN;
    }
    float m = NAN;
    for (unsigned i = 0; i < S2_COOL_MAX_ZONES; i++) {
        if (isfinite(s_min_c[i]) && (!isfinite(m) || s_min_c[i] > m)) {
            m = s_min_c[i];
        }
    }
    if (!isfinite(m)) {
        return NAN;
    }
    bool drop = hot_ok && hottest_c > m + rise_drop_c;
    for (unsigned i = 0; i < S2_COOL_MAX_ZONES && !drop; i++) {
        /* a welded zone that is not the hottest: judged against its own minimum */
        drop = isfinite(s_frame_c[i]) && isfinite(s_min_c[i]) && s_frame_c[i] > s_min_c[i] + rise_drop_c &&
               s_frame_c[i] > target_c + S2_COOL_HALF_C;
    }
    if (drop) {
        /* the kiln is heating itself during the cool (welded zone): back to dev's S2 behaviour until it re-converges */
        s_active = false;
        s_noarm = true;
        return NAN;
    }
    float f = m - S2_COOL_SLACK_C;
    if (isfinite(cap_c) && f > cap_c) {
        f = cap_c;
    }
    return f;
}
