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
#include <stdint.h>
#include <string.h>

#ifdef UI_LABEL_UTIL_HOST
/* host test provides these mocks */
typedef struct lv_obj_t lv_obj_t;
const char *lv_label_get_text(const lv_obj_t *obj);
void lv_label_set_text(lv_obj_t *obj, const char *text);
void *lv_obj_get_user_data(const lv_obj_t *obj);
void lv_obj_set_user_data(lv_obj_t *obj, void *user_data);
extern uint32_t ui_label_test_hash_mask;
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


/* LV_LABEL_LONG_DOT labels: LVGL truncates label->text in place, so
 * lv_label_get_text() never equals the text last set and the plain guard
 * never skips. Compare a 32-bit FNV-1a hash of the last-set text kept in
 * the label's own user_data instead (no bss). Only for LONG_DOT labels that
 * are written solely through this helper after build and whose user_data is
 * otherwise unused (kiln_ui.c reads user_data only on lv_button_class). */
static inline uint32_t ui_label_text_hash(const char *text)
{
    uint32_t h = 2166136261u;
    for (; *text != '\0'; text++) {
        h = (h ^ (uint8_t)*text) * 16777619u;
    }
#ifdef UI_LABEL_UTIL_HOST
    h = (h & ui_label_test_hash_mask) | ~ui_label_test_hash_mask; /* test-only: mask 0 forces every hash equal (and nonzero) */
#endif
    return h;
}

/* A 32-bit hash can collide on a fixed-text banner; also require that the
 * label's visible text (LONG_DOT leaves up to 3 trailing dots) is a prefix of
 * the new text, so a collision cannot stick. */
static inline bool ui_label_visible_prefix_matches(const char *cur, const char *text)
{
    size_t n = strlen(cur);
    for (int d = 0; d < 3 && n > 0 && cur[n - 1] == '.'; d++) {
        n--;
    }
    return strncmp(cur, text, n) == 0;
}

static inline void ui_label_set_text_if_changed_dots(lv_obj_t *label, const char *text)
{
    if (label == NULL) {
        return;
    }
    if (text == NULL) {
        lv_label_set_text(label, text);
        return;
    }
    uint32_t h = ui_label_text_hash(text);
    if ((uintptr_t)lv_obj_get_user_data(label) == (uintptr_t)h && ui_label_visible_prefix_matches(lv_label_get_text(label), text)) {
        return;
    }
    lv_obj_set_user_data(label, (void *)(uintptr_t)h);
    lv_label_set_text(label, text);
}

#endif
