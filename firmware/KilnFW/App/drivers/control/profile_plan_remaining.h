/* profile_plan_remaining -- the plan still to come from the PRESENT state, shared by the LCD graph, the dashboard exec
 * status (remaining time, finish time, cost estimate) and the host tests. Pure; header-only so every host test that
 * pulls in a consumer links it for real. PLAN-LEFT, 2026-12-25.
 *
 * Times are relative to now (out[0] = {0, cur_c}): the rest of the current segment (ramp from cur_c, the PRESENT
 * commanded setpoint, toward its target at its own rate, then its dwell; or only dwell_remaining_s when already
 * dwelling), then every later segment. Stops after an open-ended dwell. Needs room for 1 + 2 * segment_count points.
 * Returns the point count; the remaining time is out[n-1].t. A hold that waits on a condition (ramp lock, zones not at
 * temperature) is not predicted: the figure simply does not shrink while it waits. */
#ifndef PROFILE_PLAN_REMAINING_H
#define PROFILE_PLAN_REMAINING_H

#include <math.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include "profiles_types.h"
#include "profile_feasibility.h"

/* Same walk; the points are optional (out NULL / cap 0 just measures). *out_total_s receives the remaining time (the last
 * point's t; 0 when there is no present setpoint) and may be NULL. *out_known (may be NULL) is false when a segment STILL AHEAD
 * has no determinable time (zero ramp rate, open-ended dwell); one already finished never matters. The point count is returned. */
/* G4SAG-R1 M6: while a deferral lasts (the kiln creeps toward its peak under the ramp lock: the setpoint runs ahead of the reading) the climb to the peak is not the programmed ramp: slow_rate_c_per_hr > 0 with
 * slow_reading_c (the deferred zone's reading) below slow_peak_c replaces the walk's start (cur_c) by that reading and times every ramp up to and including the first segment that reaches the peak at the measured rate;
 * everything after the peak is the plan as before. A non-finite or non-positive figure: no change. */
static inline size_t profile_plan_remaining_slow(const profile_segment_t *segs, uint8_t count, uint8_t seg_idx, bool dwelling,
                                                 float cur_c, float dwell_remaining_s, profile_plan_point_t *out, size_t cap,
                                                 float *out_total_s, bool *out_known, float climb_rate_c_per_hr,
                                                 float slow_rate_c_per_hr, float slow_peak_c, float slow_reading_c)
{
    /* climb_rate_c_per_hr: the executor's own climb back of a hold that stores no rate (status.resume_climb_rate_c_per_hr); 0 or less: 100 C/h */
    size_t n = 0;
    float t = 0.0f;
    bool known = true;
    if (out_total_s != NULL) {
        *out_total_s = 0.0f;
    }
    if (out_known != NULL) {
        *out_known = false;
    }
    if (!isfinite(cur_c) || (out != NULL && cap == 0)) {
        return 0;
    }
#define PR_ADD(tt, cc)                                          \
    do {                                                        \
        if (out != NULL && n < cap) { out[n].t = (tt); out[n].c = (cc); } \
        n++;                                                    \
    } while (0)
    uint8_t slow_last = count; /* the first segment from seg_idx on whose target reaches the peak; count = no slow climb */
    if (slow_rate_c_per_hr > 0.0f && isfinite(slow_rate_c_per_hr) && isfinite(slow_peak_c) && isfinite(slow_reading_c) && slow_reading_c < slow_peak_c) {
        for (uint8_t i = seg_idx; i < count; i++) {
            if (segs[i].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP && segs[i].target_c >= slow_peak_c - 0.5f) { slow_last = i; break; }
        }
        if (slow_last < count) cur_c = slow_reading_c;
    }
    PR_ADD(0.0f, cur_c);
    for (uint8_t i = seg_idx; i < count; i++) {
        const profile_segment_t *seg = &segs[i];
        if (seg->seg_kind == PROFILE_SEG_KIND_RELAY_IO) {
            /* PLAN-RELAYSTEP: a relay/IO step has no target or rate. A blocking one holds the schedule at the present temperature for its minutes
             * (the rest of them when it is the current step: dwell_remaining_s); one that runs alongside adds nothing. The temperature carries over. */
            if (seg->io_blocking) {
                const float io_s = (i == seg_idx) ? dwell_remaining_s : (float)seg->dwell_min * 60.0f;
                if (io_s > 0.0f) {
                    t += io_s;
                    PR_ADD(t, cur_c);
                }
            }
            continue;
        }
        if (i <= slow_last && slow_last < count) {
            /* the measured climb from the reading to this segment's target (no ramp when the reading is already above it), then its dwell */
            if (seg->target_c > cur_c) {
                t += (seg->target_c - cur_c) / slow_rate_c_per_hr * 3600.0f;
                cur_c = seg->target_c;
                PR_ADD(t, cur_c);
            }
            if (seg->dwell_min >= PROFILE_EXEC_AT_OPEN_DWELL_MIN) {
                known = false;
                break;
            }
            const float dw_s = (i == seg_idx && dwelling) ? dwell_remaining_s : (float)seg->dwell_min * 60.0f;
            if (dw_s > 0.0f) {
                t += dw_s;
                PR_ADD(t, cur_c);
            }
            continue;
        }
        if (i == seg_idx && dwelling && cur_c < seg->target_c - 0.5f) {
            /* PAUSEFIX: a hold whose setpoint is still climbing back after a resume (the executor steps it back to the kiln's temperature): the climb comes first */
            t += (seg->target_c - cur_c) / (seg->ramp_c_per_hr > 0.0f ? seg->ramp_c_per_hr : (climb_rate_c_per_hr > 0.0f ? climb_rate_c_per_hr : 100.0f)) * 3600.0f; /* a rate-0 hold climbs back at the executor's own rate: the lowest stored maximum ramp of the driving zones, else 100 C/h (EXEC_RESUME_FALLBACK_RATE_C_PER_HR) */
            cur_c = seg->target_c;
            PR_ADD(t, cur_c);
        }
        if (!(i == seg_idx && dwelling)) {
            if (seg->ramp_c_per_hr > 0.0f) {
                t += fabsf(seg->target_c - cur_c) / seg->ramp_c_per_hr * 3600.0f;
            } else {
                known = false; /* a zero-rate segment still ahead: its arrival time is unknowable */
            }
            cur_c = seg->target_c;
            PR_ADD(t, cur_c);
        }
        if (seg->dwell_min >= PROFILE_EXEC_AT_OPEN_DWELL_MIN) {
            known = false; /* open-ended dwell ahead */
            break;
        }
        float dwell_s = (i == seg_idx && dwelling) ? dwell_remaining_s : (float)seg->dwell_min * 60.0f;
        if (dwell_s > 0.0f) {
            t += dwell_s;
            PR_ADD(t, cur_c);
        }
    }
#undef PR_ADD
    if (out_total_s != NULL) {
        *out_total_s = t;
    }
    if (out_known != NULL) {
        *out_known = known;
    }
    return (out != NULL && n > cap) ? cap : n;
}

static inline size_t profile_plan_remaining_rate(const profile_segment_t *segs, uint8_t count, uint8_t seg_idx, bool dwelling,
                                                 float cur_c, float dwell_remaining_s, profile_plan_point_t *out, size_t cap,
                                                 float *out_total_s, bool *out_known, float climb_rate_c_per_hr)
{
    return profile_plan_remaining_slow(segs, count, seg_idx, dwelling, cur_c, dwell_remaining_s, out, cap, out_total_s, out_known, climb_rate_c_per_hr, 0.0f, NAN, NAN);
}

static inline size_t profile_plan_remaining_ex(const profile_segment_t *segs, uint8_t count, uint8_t seg_idx, bool dwelling,
                                               float cur_c, float dwell_remaining_s, profile_plan_point_t *out, size_t cap,
                                               float *out_total_s, bool *out_known)
{
    return profile_plan_remaining_rate(segs, count, seg_idx, dwelling, cur_c, dwell_remaining_s, out, cap, out_total_s, out_known, 0.0f);
}

/* The point list only (LCD graph, tests). */
static inline size_t profile_plan_remaining(const profile_segment_t *segs, uint8_t count, uint8_t seg_idx, bool dwelling,
                                            float cur_c, float dwell_remaining_s, profile_plan_point_t *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }
    return profile_plan_remaining_ex(segs, count, seg_idx, dwelling, cur_c, dwell_remaining_s, out, cap, NULL, NULL);
}

#endif // PROFILE_PLAN_REMAINING_H
