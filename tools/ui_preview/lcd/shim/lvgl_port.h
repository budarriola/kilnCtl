/* Preview shim: replaces drivers/ui/lvgl_port.h (panel SPI and touch hardware) for the PC build.
 * Only what the pages call. Implemented in standins.c / host_port.c. */
#ifndef LVGL_PORT_H
#define LVGL_PORT_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
#include "lvgl.h"
#include "kiln_ui.h"
#include "touch_dev.h"
#ifdef __cplusplus
extern "C" {
#endif
void lvgl_port_get_last_raw_touch(uint16_t *raw_x, uint16_t *raw_y, uint16_t *z1);
void lvgl_port_reload_touch_cal(void);
bool lvgl_port_touch_is_calibrated(void);
touch_cal_support_t lvgl_port_touch_cal_support(void);
void lvgl_port_set_input_enabled(bool enabled);
uint32_t lvgl_port_inject_touch(uint16_t x, uint16_t y, bool pressed);
bool lvgl_port_get_inject_verdict(uint32_t seq, bool *out_swallowed);
size_t lvgl_port_collect_tap_targets(kiln_ui_tap_target_t *out, size_t max, bool *truncated, int32_t *out_disp_w, int32_t *out_disp_h);
bool lvgl_port_touch_is_self_calibrating(void);
lv_indev_t *lvgl_port_get_indev(void);
void lvgl_port_get_flush_stats(uint32_t *last_us, uint32_t *max_us, uint32_t *count);
#ifdef __cplusplus
}
#endif
#endif
