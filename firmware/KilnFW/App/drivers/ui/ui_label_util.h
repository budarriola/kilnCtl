#ifndef UI_LABEL_UTIL_H
#define UI_LABEL_UTIL_H

/* Redundant-redraw guard for the 1 Hz page refreshes. LVGL 9.5's
 * lv_label_set_text() reallocates and invalidates on every call even when
 * the text is identical, which on the ST7796 costs a flush (~22 ms) that
 * blocks lv_timer_handler and delays touch. Use this in periodic refresh
 * paths only. Style/color calls are separate statements and must stay
 * OUTSIDE any skip: this helper only decides whether the TEXT is re-set.
 * No stack locals, no allocation. NULL label: no-op. NULL text: forwarded
 * to lv_label_set_text() exactly as before. */

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#ifdef UI_LABEL_UTIL_HOST
/* host test provides these mocks */
typedef struct lv_obj_t lv_obj_t;
const char *lv_label_get_text(const lv_obj_t *obj);
void lv_label_set_text(lv_obj_t *obj, const char *text);
#else
#include "lvgl.h"
#endif

/* Pure decision: true when the label must be (re)written. */
static inline bool ui_label_text_needs_set(const char *cur, const char *next)
{
    if (next == NULL || cur == NULL) {
        return true;
    }
    return strcmp(cur, next) != 0;
}

static inline void ui_label_set_text_if_changed(lv_obj_t *label, const char *text)
{
    if (label == NULL) {
        return;
    }
    if (ui_label_text_needs_set(lv_label_get_text(label), text)) {
        lv_label_set_text(label, text);
    }
}

#endif
