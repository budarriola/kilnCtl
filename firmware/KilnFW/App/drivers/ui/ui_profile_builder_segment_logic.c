#include "ui_profile_builder_segment_logic.h"

#include <math.h>
#include <stdio.h>

#include "ui_unit_entry.h"

void ui_pbs_pad_capture(ui_pbs_pad_t *pad, unit_pref_t live_pref)
{
    pad->pref = live_pref;
}

float ui_pbs_pad_to_celsius(const ui_pbs_pad_t *pad, float typed, unit_pref_kind_t kind, float min_c, float max_c)
{
    return ui_unit_entry_to_celsius(typed, pad->pref, kind, min_c, max_c);
}

void ui_pbs_target_caption(unit_pref_t pref, char *out, size_t cap)
{
    snprintf(out, cap, "Target %s", unit_pref_suffix(pref));
}

void ui_pbs_ramp_caption(unit_pref_t pref, char *out, size_t cap)
{
    snprintf(out, cap, "Ramp %s/hr", unit_pref_suffix(pref));
}

const char *ui_pbs_limit_caption(unsigned segment_count, unsigned max_segments)
{
    if (segment_count >= max_segments) {
        return "Maximum 12 segments reached";
    }
    if (segment_count <= 1) {
        /* AUDIT5 LOW-5: this is the reason Delete is off, not a complaint that a valid segment is missing. */
        return "Delete is off: a profile needs 1 segment";
    }
    return "";
}

bool ui_pbs_lowhold_hint(const profile_t *p, unit_pref_t pref, char *out, size_t cap)
{
    if (out == NULL || cap == 0) return false;
    out[0] = '\0';
    if (p == NULL) return false;
    bool hit = false;
    float prev_c = -1.0e9f;
    bool have_prev = false;
    for (uint8_t i = 0; i < p->segment_count && i < PROFILE_MAX_SEGMENTS; i++) {
        const profile_segment_t *s = &p->segments[i];
        if (s->seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) continue;
        const bool heating = !have_prev || s->target_c > prev_c;
        prev_c = s->target_c;
        have_prev = true;
        if (!heating || s->dwell_min == 0u || !(s->target_c <= 120.0f)) continue;
        if (s->ramp_c_per_hr > 0.0f && s->ramp_c_per_hr <= 60.05f) continue;
        hit = true;
        break;
    }
    if (!hit) return false;
    snprintf(out, cap, "A hold at %.0f %s or lower may be overshot by several degrees. Ramp at %.0f %s/h or slower.",
             (double)unit_pref_convert(120.0f, pref, UNIT_PREF_KIND_ABSOLUTE), unit_pref_suffix(pref),
             (double)unit_pref_convert(60.0f, pref, UNIT_PREF_KIND_RATE), unit_pref_suffix(pref));
    return true;
}
