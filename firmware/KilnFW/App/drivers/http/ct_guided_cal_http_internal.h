#ifndef CT_GUIDED_CAL_HTTP_INTERNAL_H
#define CT_GUIDED_CAL_HTTP_INTERNAL_H

/* Shared plumbing of the two ct_gcal run modes (single-channel guided cal: ct_guided_cal_http.c; CT setup wizard step 8:
 * ct_commission_http.c). ONE run at a time across both modes: the claims, the busy flag, the task handle, the poll
 * dead-man stamp, the run token and the relay-on supervision live here. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_http_server.h"
#include "freertos/FreeRTOS.h"

#include "kilnlink/kilnlink_param_value.h"
#include "safety_cfg_store.h"
#include "ct_gcal_supervise.h"
#include "ct_guided_cal_glue.h"
#include "safety_link.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CTG_TASK_STACK 8192
#define CTG_CLAIM_LIMIT_MS (CGC_ON_MAX_MS + 25000u)

typedef enum { CTG_MODE_NONE = 0, CTG_MODE_CHANNEL, CTG_MODE_COMMISSION } ctg_mode_t;

void ctg_set_link(SafetyLinkClass *link);
SafetyLinkClass *ctg_link(void);
portMUX_TYPE *ctg_mux(void);

uint32_t ctg_now_ms(void);
float ctg_counts_to_mv(uint16_t counts, size_t ch);
void ctg_sample(float out_mv[3]);               /* NaN = invalid */
bool ctg_energize(uint8_t relay_mask);          /* relay, heat claim, K4 closed; arms the claim limit */
void ctg_off(void);                             /* relays first, claim second; safe with no claim held */
const char *ctg_gate(void);                     /* mode-neutral h_gate (view + start snapshot) */
bool ctg_get_old(uint8_t ch, float *a_fs, float *zero_mv);
bool ctg_committed_row(uint16_t id, safety_cfg_param_t *out);
bool ctg_pico_read_param(uint16_t id, uint8_t want_type, kilnlink_param_value_t *out);
void ctg_cfg_snapshot(cgcg_cfg_snap_t *out);

/* Running engine's relay state, published by the task BEFORE each tick so ctg_gate()/supervision see this mode's run. */
void ctg_view_set(const ctg_view_t *v);
const char *ctg_supervise(ctg_supervise_t *sv);

/* Run bookkeeping. */
bool ctg_busy(void);
ctg_mode_t ctg_mode(void);           /* mode of the active run, or of the last one */
uint32_t ctg_token(void);
void ctg_stamp_poll(void);
uint32_t ctg_last_poll_ms(void);
bool ctg_poll_with_token_query(httpd_req_t *req);   /* GET ?token=: stamps the heartbeat when it matches; true = matched */
bool ctg_poll_with_token_value(uint32_t supplied);  /* true = matched the run token */
bool ctg_cancel_requested(void);
void ctg_request_cancel(void);

/* Start gates + claims shared by both modes. On refusal the reply is already sent (*refused true). On acceptance the
 * claims are held, busy is set and the config snapshot taken: the caller must either ctg_launch() or ctg_start_abort(). */
esp_err_t ctg_start_preflight(httpd_req_t *req, bool *refused);
void ctg_start_abort(void);
/* Creates the task (name ct_gcal), registers its stack margin, stamps poll/token. false = could not create (aborted). */
bool ctg_launch(void (*task_fn)(void *), ctg_mode_t mode);
/* Last statement block of every task: releases claims in the right order and deletes the task. */
void ctg_task_exit(void) __attribute__((noreturn));

esp_err_t ctg_send_json(httpd_req_t *req, const char *status, const char *json);
esp_err_t ctg_refuse(httpd_req_t *req, const char *status, const char *why); /* {ok:false,error,reason} */
size_t ctg_json_escape(char *dst, size_t cap, const char *src);

void ct_commission_http_init(void);
/* Hand-offs implemented by the mode files. */
esp_err_t ct_commission_http_get(httpd_req_t *req);   /* GET reply for a commission run */
esp_err_t ct_commission_http_post(httpd_req_t *req, const char *act, const char *body);
bool ct_commission_http_wants_get(void);              /* commission run exists (active or last) */
bool ct_commission_http_is_cs_action(const char *act);

#ifdef __cplusplus
}
#endif
#endif
