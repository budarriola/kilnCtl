#include "ui_page_safety_logic.h"

#include <stdio.h>
#include <string.h>

#include "../control/cooling_text.h"
#include "../safety/safety_link.h" // SAFETY_LINK_DIAG_STATE_TRIPPED, SAFETY_LINK_STALE_MS

ui_safety_view_t ui_safety_view_derive(bool diag_ever_received, uint8_t diag_state, uint32_t diag_age_ms)
{
    ui_safety_view_t v = { .tripped_live = false, .diag_unknown = true };
    if (!diag_ever_received) {
        return v;
    }
    /* EL-02: a cached TRIPPED is shown as tripped at any age. The relay authority keeps heat blocked on it at any
     * age, so the display must not grey it out as "not tripped" because STATUS went quiet. The clear itself is
     * still refused by safety_link_send_clear_trip() on a DIAG older than SAFETY_LINK_DIAG_FRESH_MS. */
    if (diag_state == SAFETY_LINK_DIAG_STATE_TRIPPED) {
        v.diag_unknown = false;
        v.tripped_live = true;
        return v;
    }
    if (diag_age_ms >= SAFETY_LINK_STALE_MS) {
        return v;
    }
    v.diag_unknown = false;
    v.tripped_live = (diag_state == SAFETY_LINK_DIAG_STATE_TRIPPED);
    return v;
}

ui_safety_clear_verdict_t ui_safety_clear_verdict(const ui_safety_view_t *view, bool has_admin)
{
    if (view == NULL || !view->tripped_live) {
        return UI_SAFETY_CLEAR_NOT_TRIPPED;
    }
    if (!has_admin) {
        return UI_SAFETY_CLEAR_NEEDS_ADMIN;
    }
    return UI_SAFETY_CLEAR_SEND;
}

void ui_format_span(uint64_t secs, char *buf, unsigned long buf_len)
{
    if (secs < 60u) {
        snprintf(buf, buf_len, "%lu s", (unsigned long)secs);
    } else if (secs < 3600u) {
        snprintf(buf, buf_len, "%lu min %02lu s", (unsigned long)(secs / 60u), (unsigned long)(secs % 60u));
    } else if (secs < 86400u) {
        snprintf(buf, buf_len, "%lu h %02lu min", (unsigned long)(secs / 3600u), (unsigned long)((secs % 3600u) / 60u));
    } else {
        snprintf(buf, buf_len, "%lu d %lu h %02lu min", (unsigned long)(secs / 86400u), (unsigned long)((secs % 86400u) / 3600u),
                 (unsigned long)((secs % 3600u) / 60u));
    }
}

void ui_safety_format_age(uint32_t age_ms, char *buf, unsigned long buf_len)
{
    char span[32];
    ui_format_span(age_ms / 1000u, span, sizeof(span));
    snprintf(buf, buf_len, "%s ago", span);
}

size_t ui_safety_s6a_why(bool run_faulted, unsigned guard, char *out, size_t cap)
{
    if (out == NULL || cap == 0u) {
        return 0u;
    }
    const char *words = "The main controller stopped the kiln.";
    char one[48];
    if (run_faulted && guard != 0u) {
        /* cooling_text_fault_words() ends with a space ("Fault: not heating. "): the same words the Home page shows after the trip. */
        snprintf(one, sizeof(one), "%s", cooling_text_fault_words(guard));
        size_t n = strlen(one);
        while (n > 0u && one[n - 1u] == ' ') {
            one[--n] = '\0';
        }
        words = one;
    }
    const int n = snprintf(out, cap, "%s", words);
    return n < 0 ? 0u : ((size_t)n < cap ? (size_t)n : cap - 1u);
}

size_t ui_safety_s6a_cause_line(bool run_faulted, unsigned guard, char *out, size_t cap)
{
    if (out == NULL || cap == 0u) {
        return 0u;
    }
    char why[48];
    why[0] = '\0';
    if (run_faulted && guard != 0u) {
        (void)ui_safety_s6a_why(true, guard, why, sizeof(why));
    }
    const int n = snprintf(out, cap, "Detected: The main controller stopped the kiln.%s%s", why[0] ? " " : "", why);
    return n < 0 ? 0u : ((size_t)n < cap ? (size_t)n : cap - 1u);
}
