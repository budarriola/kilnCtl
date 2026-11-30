// Guided CT calibration HTTP surface -- see ct_guided_cal_http.c.
#ifndef CT_GUIDED_CAL_HTTP_H
#define CT_GUIDED_CAL_HTTP_H

#include <stdbool.h>

#include "esp_err.h"
#include "safety_link.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Registers GET/POST /api/safety/commissioning/ct_guided_cal. `link` may be NULL (handlers then refuse). */
esp_err_t ct_guided_cal_http_start(SafetyLinkClass *link_or_null);

/* True from a successful start until the task has released its claims (relays off, K4 claim released). */
bool ct_guided_cal_http_is_active(void);

#ifdef __cplusplus
}
#endif
#endif
