// test_lowlink_wiring.c -- source-text scans pinning the UP-01, BW-01, BW-02, BW-03 fixes
// (docs/KNOWN_ISSUES.md). The files are not host-compilable; fail closed if not found.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"

static const char *find_body(const char *text, const char *sig, size_t *out_len)
{
    const char *s = strstr(text, sig);
    if (!s) return NULL;
    const char *open = strchr(s, '{');
    if (!open) return NULL;
    const char *close = strstr(open, "\n}");
    if (!close) return NULL;
    *out_len = (size_t)(close - open);
    return open;
}

static char *body_of(const char *rel, const char *sig)
{
    const char *cand[3];
    char a[256], b[256], c[256];
    snprintf(a, sizeof a, "../drivers/%s", rel);
    snprintf(b, sizeof b, "App/drivers/%s", rel);
    snprintf(c, sizeof c, "firmware/KilnFW/App/drivers/%s", rel);
    cand[0] = a; cand[1] = b; cand[2] = c;
    char *text = test_read_source_anchored(__FILE__, a, cand, 3);
    if (!text) return NULL;
    size_t len = 0;
    const char *body = find_body(text, sig, &len);
    char *out = NULL;
    if (body) {
        out = (char *)malloc(len + 1);
        if (out) { memcpy(out, body, len); out[len] = '\0'; }
    }
    free(text);
    return out;
}

static void check_oa02(void)
{
    TEST_SECTION("OA-02: Pico auto-update waits for the ESP image to be VALID");
    char *w = body_of("net/pico_auto_update_boot.c", "wait_for_esp_image_confirmed(void)");
    TEST_CHECK(w != NULL, "could not locate wait_for_esp_image_confirmed body");
    if (w) {
        TEST_CHECK(strstr(w, "esp_ota_get_state_partition") != NULL && strstr(w, "ESP_OTA_IMG_VALID") != NULL,
                   "gate must read the otadata state and require VALID");
        free(w);
    }
    char *t = body_of("net/pico_auto_update_boot.c", "pico_auto_update_task(void *arg)");
    TEST_CHECK(t != NULL, "could not locate pico_auto_update_task body");
    if (t) {
        const char *off = strstr(t, "goto done;");
        const char *gate = strstr(t, "wait_for_esp_image_confirmed();");
        const char *use = strstr(t, "pico_image_embedded_describe");
        TEST_CHECK(off != NULL && gate != NULL && use != NULL && off < gate && gate < use,
                   "gate must run after the compiled-off exit and before any image/decision work");
        free(t);
    }
}

static void check_up01(void)
{
    TEST_SECTION("UP-01: attempt_update_acquire re-checks run/interlocks after the claim");
    char *fn = body_of("net/pico_auto_update_boot.c", "attempt_update_acquire(");
    TEST_CHECK(fn != NULL, "could not locate attempt_update_acquire body");
    if (!fn) return;
    const char *claim = strstr(fn, "ota_http_update_try_begin");
    const char *recheck = claim ? strstr(claim, "relay_authority_heat_run_active") : NULL;
    TEST_CHECK(claim != NULL && recheck != NULL, "heat-run recheck must follow the claim");
    /* The recheck runs while this task holds the PICO claim, so it must use the claim-held variant:
     * the plain update gate counts that claim as "another update in progress" and refused every
     * auto-update attempt (kiln 2026-11-29). */
    TEST_CHECK(recheck != NULL &&
               strstr(recheck, "ota_http_check_update_interlocks_claim_held(OTA_HTTP_CONTEXT_PICO") != NULL &&
               strstr(recheck, "if (profile_running || autotune_running || gate2 != OTA_INTERLOCK_OK)") != NULL &&
               strstr(recheck, "ota_http_update_end") != NULL,
               "recheck must re-read interlocks and release the claim on refusal");
    free(fn);
}

static void check_bw01(void)
{
    TEST_SECTION("BW-01: forget network returns the NVS save error");
    char *fn = body_of("net/wifi_prov_api.c", "esp_err_t do_forget_network(");
    TEST_CHECK(fn != NULL, "could not locate do_forget_network body");
    if (!fn) return;
    const char *save = strstr(fn, "nvs_save_saved_nets()");
    TEST_CHECK(save != NULL && strstr(save, "return err;") != NULL, "must return err after a failed save");
    free(fn);
}

static void check_bw02(void)
{
    TEST_SECTION("BW-02: AP teardown flags cleared only after set_mode(STA) succeeds");

    const char *cand[3] = {"../drivers/net/wifi_prov_link.c", "App/drivers/net/wifi_prov_link.c",
                           "firmware/KilnFW/App/drivers/net/wifi_prov_link.c"};
    char *t = test_read_source_anchored(__FILE__, cand[0], cand, 3);
    TEST_CHECK(t != NULL, "could not locate wifi_prov_link.c");
    if (!t) return;
    int n = 0;
    const char *p = t;
    while ((p = strstr(p, "esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);")) != NULL) {
        const char *clr = strstr(p, "ap_fallback_active = false");
        const char *ret = strstr(p, "will retry");
        const char *rr = ret ? strstr(ret, "return;") : NULL;
        TEST_CHECK(clr != NULL && ret != NULL && rr != NULL && rr < clr,
                   "flag clear must come after the failure early return");
        n++;
        p += 10;
    }
    TEST_CHECK(n == 2, "expected exactly two AP-teardown set_mode(STA) sites");
    free(t);
}

static void check_bw03(void)
{
    TEST_SECTION("BW-03: factory reset folds esp_wifi_restore failure into first_err");
    const char *cand[3] = {"../drivers/http/factory_reset.c", "App/drivers/http/factory_reset.c",
                           "firmware/KilnFW/App/drivers/http/factory_reset.c"};
    char *t = test_read_source_anchored(__FILE__, cand[0], cand, 3);
    TEST_CHECK(t != NULL, "could not locate factory_reset.c");
    if (!t) return;
    const char *r = strstr(t, "esp_err_t restore_err = esp_wifi_restore();");
    const char *f = r ? strstr(r, "first_err = restore_err;") : NULL;
    const char *end = r ? strstr(r, "esp_wifi_set_storage(WIFI_STORAGE_RAM)") : NULL;
    TEST_CHECK(f != NULL && end != NULL && f < end, "restore_err must be folded into first_err");
    free(t);
}

static void check_pm(void)
{
    TEST_SECTION("PM-03/04/06: scratch fallback logged, LVGL create retried, OTA part primed");
    char *fn = body_of("persist/persist_scratch.h", "static inline void *persist_scratch_alloc(");
    TEST_CHECK(fn != NULL && strstr(fn, "s_fallbacks++") != NULL && strstr(fn, "ESP_LOGW") != NULL,
               "persist_scratch_alloc must count and log the internal fallback");
    free(fn);
    char *t = body_of("ui/ui_page_diagnostics.c", "void ui_page_diagnostics_prime_ota_state(void)");
    TEST_CHECK(t != NULL && strstr(t, "hal_sysinfo_get_running_partition") != NULL,
               "prime must read the running partition");
    free(t);
    t = body_of("ui/ui_page_diagnostics.c", "static void build_firmware_statics(void)");
    TEST_CHECK(t != NULL && strstr(t, "hal_sysinfo_get_running_partition") == NULL,
               "LVGL builder must not call hal_sysinfo_get_running_partition");
    free(t);
}

static void check_lcd_kiln_nvs(void)
{
    TEST_SECTION("LCD diagnostics NVS row reads the kiln_nvs partition and says so");
    char *t = body_of("ui/ui_page_diagnostics.c", "static void build_nvs_statics(void)");
    TEST_CHECK(t != NULL && strstr(t, "hal_kv_stats(\"kiln_nvs\", &stats)") != NULL,
               "build_nvs_statics must call hal_kv_stats(\"kiln_nvs\", ...)");
    free(t);
    const char *cand[3] = {"../drivers/ui/ui_page_diagnostics.c", "App/drivers/ui/ui_page_diagnostics.c",
                           "firmware/KilnFW/App/drivers/ui/ui_page_diagnostics.c"};
    char *f = test_read_source_anchored(__FILE__, cand[0], cand, 3);
    TEST_CHECK(f != NULL && strstr(f, "build_stat_row(psram_page, \"kiln_nvs used/free/total\"") != NULL,
               "row label must name the kiln_nvs partition");
    free(f);
}

static void check_estop_update_standdown(void)
{
    TEST_SECTION("E-stop update (owner 2026-11-29): stand-down on a trip BEGIN would refuse, retry, outcome");
    char *fn = body_of("net/pico_auto_update_boot.c", "attempt_update_acquire(");
    TEST_CHECK(fn != NULL, "could not locate attempt_update_acquire body");
    if (fn) {
        const char *mask = strstr(fn, "ota_pico_relay_trip_mask_allows_begin(trip_st.diag_trip_mask)");
        const char *tripped = strstr(fn, "SAFETY_LINK_DIAG_STATE_TRIPPED");
        const char *claim = strstr(fn, "ota_http_update_try_begin");
        TEST_CHECK(mask != NULL && tripped != NULL && claim != NULL && tripped < claim && mask < claim,
                   "the trip stand-down (TRIPPED + mask check) runs before the claim is taken");
        TEST_CHECK(mask != NULL && strstr(mask, "return false;") != NULL && strstr(mask, "return false;") < claim,
                   "the stand-down returns false before the claim");
        free(fn);
    }
    char *w = body_of("net/pico_auto_update_boot.c", "wait_for_trip_allows_begin(void)");
    TEST_CHECK(w != NULL, "could not locate wait_for_trip_allows_begin body");
    if (w) {
        TEST_CHECK(strstr(w, "ota_pico_relay_trip_mask_allows_begin(") != NULL && strstr(w, "vTaskDelay") != NULL &&
                       strstr(w, "TRIP_WAIT_TIMEOUT_MS") != NULL,
                   "the retry wait polls the same mask predicate, sleeps, and is bounded");
        TEST_CHECK(strstr(w, "ota_http_update_try_begin") == NULL, "the wait never holds the update claim");
        const char *to = strstr(w, "waited_ms >= TRIP_WAIT_TIMEOUT_MS");
        const char *ret_false = to ? strstr(to, "return false;") : NULL;
        TEST_CHECK(to != NULL && ret_false != NULL && ret_false - to < 80,
                   "after the timeout the wait gives up (returns false) instead of looping forever");
        free(w);
    }
    char *t = body_of("net/pico_auto_update_boot.c", "pico_auto_update_task(void *arg)");
    TEST_CHECK(t != NULL, "could not locate pico_auto_update_task body");
    if (t) {
        const char *wait = strstr(t, "wait_for_trip_allows_begin()");
        const char *att = strstr(t, "attempt_update_embedded(&emb");
        const char *pub = strstr(t, "publish_relay_outcome()");
        TEST_CHECK(wait != NULL && att != NULL && wait < att, "the trip wait runs before the attempt");
        /* A timed-out wait falls through to attempt_update_acquire()'s own stand-down: its result is ignored
         * here and the task itself spends no attempt budget between the wait and the attempt. */
        TEST_CHECK(wait != NULL && att != NULL && wait >= t + 6 && strncmp(wait - 6, "(void)", 6) == 0,
                   "the wait result is ignored (a timeout falls through to the acquire stand-down)");
        const char *rec = wait ? strstr(wait, "pico_update_attempts_record") : NULL;
        TEST_CHECK(wait != NULL && att != NULL && (rec == NULL || rec > att),
                   "no attempt is recorded between the wait and the attempt");
        TEST_CHECK(pub != NULL && att != NULL && att < pub, "the relay outcome is published after the attempt starts");
    }
    char *po = body_of("net/pico_auto_update_boot.c", "publish_relay_outcome(void)");
    TEST_CHECK(po != NULL, "could not locate publish_relay_outcome body");
    if (po) {
        const char *cmp = strstr(po, "rs.run_seq != my_run_seq");
        const char *cmp_ret = cmp ? strstr(cmp, "return RELAY_OUTCOME_UNKNOWN;") : NULL;
        TEST_CHECK(cmp != NULL && cmp_ret != NULL && cmp_ret - cmp < 200,
                   "the outcome is tied to this attempt's relay run: a changed run_seq abandons the publish");
        TEST_CHECK(strstr(po, "set_last_decision(text, true)") == NULL,
                   "a finished relay never claims is_match (readiness would print the fixed 'matches' text)");
        free(po);
    }
    if (t) {
        /* OTA review M3 (2026-12-18): the decision is re-evaluated instead of once per boot. */
        const char *loop = strstr(t, "uint32_t retry_ms = 0;");
        const char *dec = strstr(t, "pico_auto_update_decide(&in");
        const char *brk = strstr(t, "if (retry_ms == 0u)");
        const char *slp = brk ? strstr(brk, "vTaskDelay(pdMS_TO_TICKS(1000u))") : NULL;
        TEST_CHECK(loop != NULL && dec != NULL && brk != NULL && loop < dec && dec < brk,
                   "M3: the decision runs inside a retry loop that ends only when retry_ms stays 0");
        TEST_CHECK(slp != NULL, "M3: the loop sleeps between passes (no busy loop)");
        const char *df = strstr(t, "case PICO_AUTO_UPDATE_DEFER_FIRING:");
        const char *df_retry = df ? strstr(df, "retry_ms = pico_auto_update_defer_backoff_ms(defer_streak++)") : NULL;
        const char *df_end = df ? strstr(df, "case PICO_AUTO_UPDATE_NEEDED:") : NULL;
        TEST_CHECK(df_retry != NULL && df_end != NULL && df_retry < df_end,
                   "MED-3: a firing deferral re-checks with the 30 s -> 10 min backoff");
        const char *ld = strstr(t, "case PICO_AUTO_UPDATE_LINK_DOWN:");
        const char *ld_retry = ld ? strstr(ld, "retry_ms = RETRY_PERIOD_MS") : NULL;
        const char *ld_next = ld ? strstr(ld, "case PICO_AUTO_UPDATE_DEFER_FIRING:") : NULL;
        TEST_CHECK(ld_retry != NULL && ld_next != NULL && ld_retry < ld_next, "M3: LINK_DOWN re-checks every 30 s");
        const char *def = strstr(t, "outcome == RELAY_OUTCOME_DEFERRED");
        TEST_CHECK(def != NULL && strstr(def, "pico_auto_update_defer_backoff_ms(defer_streak++)") != NULL &&
                       strstr(t, "pico_update_attempts_refund_attempt") == NULL,
                   "MED-3: a deferred relay backs off and there is no refund mechanism");
        const char *done_br = strstr(t, "outcome == RELAY_OUTCOME_DONE");
        const char *dst = done_br ? strstr(done_br, "defer_streak = 0;") : NULL;
        const char *fail_br = done_br ? strstr(done_br, "last attempt failed; retrying") : NULL;
        TEST_CHECK(dst != NULL && fail_br != NULL && dst < fail_br && strstr(t, "uint32_t defer_streak = 0;") != NULL,
                   "MED-3: the deferral streak is reset after a completed transfer");
        char *pro = body_of("net/pico_auto_update_boot.c", "static relay_outcome_t publish_relay_outcome(void)");
        char *stl = body_of("net/pico_auto_update_boot.c", "static bool attempt_update_staged_locked(");
        char *hk = body_of("net/pico_auto_update_boot.c", "static bool attempt_begin_hook(void)");
        TEST_CHECK(pro != NULL && strstr(pro, "pico_update_attempts_record_attempt(") == NULL && hk != NULL &&
                       strstr(hk, "pico_update_attempts_record_attempt(") != NULL &&
                       stl != NULL && strstr(stl, "ota_pico_relay_set_begin_hook(attempt_begin_hook)") != NULL,
                   "LOW-D: the attempt is recorded by the relay-task begin hook, not by the 1 s poll");
        free(hk);
        TEST_CHECK(stl != NULL && strstr(stl, "pico_update_attempts_record_attempt(") == NULL,
                   "MED-3: nothing is recorded before the relay is started");
        free(pro);
        free(stl);
        TEST_CHECK(strstr(t, "pending_warning(") != NULL, "M3: pending states surface the 'Safety processor update pending' warning");
        TEST_CHECK(strstr(t, "hold_begin_if_post_install(esp_image_pending_verify())") != NULL,
                   "M3: the post-install hold starts only for an unconfirmed fresh ESP install");
        TEST_CHECK(strstr(t, "if (d != PICO_AUTO_UPDATE_LINK_DOWN) {") != NULL,
                   "M3: LINK_DOWN is not a Pico decision: the hold stays through it");
        free(t);
    }
    char *he = body_of("net/pico_auto_update_boot.c", "static void hold_end(void)");
    TEST_CHECK(he != NULL && strstr(he, "pico_auto_update_state_set_post_install_hold(false, NULL)") != NULL,
               "LOW-1: hold_end() clears the readiness post-install hold itself");
    free(he);
    char *hs = body_of("net/pico_auto_update_boot.c", "static void hold_service(void)");
    TEST_CHECK(hs != NULL && strstr(hs, "POST_INSTALL_HOLD_MAX_MS") != NULL &&
                   strstr(hs, "pico_auto_update_state_set_post_install_hold(false, NULL)") != NULL &&
                   strstr(hs, "pending_warning(") != NULL,
               "M3: the post-install hold is bounded and falls back to the warning");
    free(hs);
}

static void check_gcal_live_conflict_and_heater_watch(void)
{
    TEST_SECTION("Guided CT cal: start refuses a live zone conflict; a heater sharing the relay is always watched");
    char *fn = body_of("http/ct_guided_cal_common.c", "esp_err_t ctg_start_preflight(");
    TEST_CHECK(fn != NULL, "could not locate ctg_start_preflight body");
    if (fn) {
        TEST_CHECK(strstr(fn, "in.zone_live_conflict = zones_config_get_live_conflict(") != NULL,
                   "ctg_start_preflight must fill zone_live_conflict from zones_config_get_live_conflict");
        free(fn);
    }
    char *wm = body_of("control/ct_gcal_supervise.c", "uint8_t ctg_watch_mask(");
    TEST_CHECK(wm != NULL, "could not locate ctg_watch_mask body");
    if (wm) {
        TEST_CHECK(strstr(wm, "rm & v->relay_mask") != NULL,
                   "ctg_watch_mask must add zones whose relay overlaps the energized relay");
        TEST_CHECK(strstr(wm, "!h->zone_relay_mask(h->ctx, zi, &rm) ||") != NULL,
                   "ctg_watch_mask must watch a zone whose relay mask is unreadable (fail closed)");
        free(wm);
    }
}

static void check_gcal_zone_field_is_strict(void)
{
    TEST_SECTION("Guided CT cal: zone=2x is refused like ch=1x (the whole field must be a number)");
    char *fn = body_of("http/ct_guided_cal_http.c", "static esp_err_t post_handler(");
    TEST_CHECK(fn != NULL, "could not locate post_handler body");
    if (fn) {
        TEST_CHECK(strstr(fn, "strtol(zt, &zend, 10)") != NULL && strstr(fn, "*zend != '\\0'") != NULL,
                   "the zone field is parsed with an end check");
        free(fn);
    }
}

static void check_sweep_task_wires_relays_dropped(void)
{
    TEST_SECTION("Current sweep: the real task wires the relays-dropped check into its zone dependencies");
    char *fn = body_of("control/zones_current_sweep_task.c", "static void zone_sweep_task(");
    TEST_CHECK(fn != NULL, "could not locate zone_sweep_task body");
    if (fn) {
        TEST_CHECK(strstr(fn, ".relays_dropped = zone_sweep_hw_relays_dropped") != NULL,
                   "zone_sweep_task must pass relays_dropped, or a forced-off measurement would be stored");
        free(fn);
    }
}

static void check_gcal_gate_sees_dropped_relays(void)
{
    TEST_SECTION("Guided CT cal: the gate ends the run when a commanded relay is switched off mid-measurement");
    char *fn = body_of("http/ct_guided_cal_common.c", "const char *ctg_gate(");
    TEST_CHECK(fn != NULL, "could not locate ctg_gate body");
    if (fn) {
        TEST_CHECK(strstr(fn, "cgcg_relays_dropped(kiln_io_get_relay_shadow(s_hw_io), expected)") != NULL,
                   "ctg_gate must refuse when a relay the run commanded on is off in the shadow");
        free(fn);
    }
}

static void check_gcal_start_refuses_danger_mode_and_update(void)
{
    TEST_SECTION("Guided CT cal: start refuses while danger mode is open or an update runs");
    char *fn = body_of("http/ct_guided_cal_common.c", "esp_err_t ctg_start_preflight(");
    TEST_CHECK(fn != NULL, "could not locate ctg_start_preflight body");
    if (fn) {
        const char *claim = strstr(fn, "relay_authority_heat_sweep_claim_begin()");
        const char *dm = strstr(fn, "danger_mode_blocks_start()");
        TEST_CHECK(claim != NULL && dm != NULL && claim < dm,
                   "danger mode is read AFTER the claim is published (so one of the two sides refuses)");
        TEST_CHECK(strstr(fn, "ota_http_heat_blocked_by_update(") != NULL, "an update running refuses the start");
        TEST_CHECK(strstr(fn, "close it first") != NULL, "the refusal tells the user what to do");
        free(fn);
    }
}

static void check_gcal_snapshot_before_start(void)
{
    TEST_SECTION("Guided CT cal: config snapshot taken before the engine start runs the gate");
    /* The engine start calls the gate hook synchronously, which compares s_cfg_start with the live config: a
     * snapshot taken after it refused every start (kiln 2026-11-29). Exactly one snapshot, in the shared preflight,
     * and both start paths must run the preflight before their engine start. */
    char *pre = body_of("http/ct_guided_cal_common.c", "esp_err_t ctg_start_preflight(");
    TEST_CHECK(pre != NULL, "could not locate ctg_start_preflight body");
    if (pre) {
        const char *snap = strstr(pre, "ctg_cfg_snapshot(&s_cfg_start);");
        TEST_CHECK(snap != NULL && strstr(snap + 1, "ctg_cfg_snapshot(&s_cfg_start);") == NULL,
                   "exactly one start snapshot, taken inside the shared preflight");
        free(pre);
    }
    char *fn = body_of("http/ct_guided_cal_http.c", "static esp_err_t start_locked(");
    TEST_CHECK(fn != NULL, "could not locate start_locked body");
    if (fn) {
        const char *p = strstr(fn, "ctg_start_preflight(");
        const char *st = strstr(fn, "cgc_start(&s_cgc");
        TEST_CHECK(p != NULL && st != NULL && p < st, "single-channel: ctg_start_preflight must come before cgc_start");
        free(fn);
    }
    char *cs = body_of("http/ct_commission_http.c", "static esp_err_t cs_start(");
    TEST_CHECK(cs != NULL, "could not locate cs_start body");
    if (cs) {
        const char *p = strstr(cs, "ctg_start_preflight(");
        const char *st = strstr(cs, "cce_start(&s_e");
        TEST_CHECK(p != NULL && st != NULL && p < st, "commission: ctg_start_preflight must come before cce_start");
        free(cs);
    }
}

static void check_ct_setup_glue_contract(void)
{
    TEST_SECTION("CT setup glue: run token on every cs_* action, channel cancel refused, mutex-guarded snapshot, k_ct fallback");
    char *post = body_of("http/ct_commission_http.c", "esp_err_t ct_commission_http_post(");
    TEST_CHECK(post != NULL, "could not locate ct_commission_http_post body");
    if (post) {
        const char *start = strstr(post, "\"cs_start\"");
        const char *tok = strstr(post, "ctg_poll_with_token_value(");
        const char *heat = strstr(post, "\"cs_heat\"");
        const char *cancel = strstr(post, "\"cs_cancel\"");
        TEST_CHECK(start && tok && heat && start < tok && tok < heat, "the token check runs before every cs_* action except cs_start");
        TEST_CHECK(cancel && strstr(post, "\"403 Forbidden\"") != NULL && strstr(post, "belongs to another page") != NULL,
                   "a missing or wrong token is refused with the other-page text");
        free(post);
    }
    char *cancel = body_of("http/ct_guided_cal_http.c", "static esp_err_t post_handler(");
    TEST_CHECK(cancel != NULL, "could not locate post_handler body");
    if (cancel) {
        const char *c = strstr(cancel, "strcmp(act, \"cancel\")");
        const char *r = c ? strstr(c, "CT setup is running in the setup wizard") : NULL;
        const char *rc = c ? strstr(c, "ctg_request_cancel();") : NULL;
        TEST_CHECK(r != NULL && rc != NULL && r < rc, "channel cancel is refused while a CT setup run is active, before it cancels");
        free(cancel);
    }
    char *pub = body_of("http/ct_commission_http.c", "static void publish(");
    TEST_CHECK(pub != NULL, "could not locate publish body");
    if (pub) {
        TEST_CHECK(strstr(pub, "portENTER_CRITICAL") == NULL && strstr(pub, "pub_lock();") != NULL,
                   "the ~1.6 KB snapshot is copied under a mutex, not a spinlock");
        free(pub);
    }
    char *get = body_of("http/ct_commission_http.c", "esp_err_t ct_commission_http_get(");
    TEST_CHECK(get != NULL, "could not locate ct_commission_http_get body");
    if (get) {
        TEST_CHECK(strstr(get, "portENTER_CRITICAL") == NULL, "GET copies the snapshot under the mutex too");
        TEST_CHECK(strstr(get, "bool own = ctg_poll_with_token_query(req);") != NULL, "GET reports whether it carried the run token");
        free(get);
    }
    char *pk = body_of("http/ct_commission_http.c", "static float c_pico_k(");
    TEST_CHECK(pk != NULL, "could not locate c_pico_k body");
    if (pk) {
        const char *rd = strstr(pk, "ctg_pico_read_param(");
        const char *fb = strstr(pk, "ctg_committed_row(");
        TEST_CHECK(rd != NULL && fb != NULL && rd < fb, "k_ct: Pico read first, committed ESP row as the fallback");
        free(pk);
    }
    char *task = body_of("http/ct_commission_http.c", "static void ctm_task(");
    TEST_CHECK(task != NULL, "could not locate ctm_task body");
    if (task) {
        const char *k = strstr(task, "c_pico_k(NULL");
        const char *cm = strstr(task, "ctc_commit(");
        TEST_CHECK(k != NULL && cm != NULL && k < cm, "an unknown k_ct fails the commit before anything is sent");
        free(task);
    }
    char *cs = body_of("http/ct_commission_http.c", "static esp_err_t cs_start(");
    TEST_CHECK(cs != NULL, "could not locate cs_start body");
    if (cs) {
        const char *l = strstr(cs, "ctg_launch(");
        const char *inv = l ? strstr(l, "memset(&s_pub, 0, sizeof(s_pub));") : NULL;
        TEST_CHECK(inv != NULL, "a failed launch invalidates the published run");
        free(cs);
    }
}

static void flush_before(const char *rel, const char *sig, const char *after_marker, const char *label)
{
    char *b = body_of(rel, sig);
    TEST_CHECK(b != NULL, "could not locate reboot function body");
    if (!b) return;
    const char *f = strstr(b, "relay_cycles_flush_logged(");
    const char *m = strstr(b, after_marker);
    char msg[160];
    snprintf(msg, sizeof msg, "%s: relay wear counts are flushed before the reboot step", label);
    TEST_CHECK(f != NULL && m != NULL && f < m, msg);
    free(b);
}

static void check_relay_cycles_pre_reboot_flush(void)
{
    TEST_SECTION("relay_cycles: every planned reboot flushes the wear counts first; idle ticks persist them every 2 h");
    flush_before("http/sw_reset_http.c", "sw_reset_reboot_task(void *arg)", "safety_link_send_announce_reboot", "sw_reset");
    flush_before("http/ota_http_recovery.c", "ota_recovery_exit_reboot_task(void *arg)", "hal_wdt_reboot();", "recovery_exit");
    flush_before("http/ota_http_recovery.c", "ota_recovery_boot_reboot_task(void *arg)", "safety_link_send_announce_reboot",
                 "recovery_boot");
    char *e = body_of("http/ota_http_esp.c", "esp_err_t ota_esp_rollback_post_handler(");
    TEST_CHECK(e != NULL, "could not locate the ESP rollback handler body");
    if (e) {
        const char *f = strstr(e, "relay_cycles_flush_logged(");
        const char *s = strstr(e, "ota_rollback_reboot_schedule() == ESP_OK");
        TEST_CHECK(f != NULL && s != NULL && f < s, "ota_rollback: wear counts are flushed before the reboot timer is armed");
        free(e);
    }
}

void run_test_lowlink_wiring(void)
{
    check_ct_setup_glue_contract();
    check_gcal_snapshot_before_start();
    check_gcal_gate_sees_dropped_relays();
    check_sweep_task_wires_relays_dropped();
    check_gcal_zone_field_is_strict();
    check_gcal_start_refuses_danger_mode_and_update();
    check_gcal_live_conflict_and_heater_watch();
    check_estop_update_standdown();
    check_lcd_kiln_nvs();
    check_pm();
    check_up01();
    check_oa02();
    check_bw01();
    check_bw02();
    check_bw03();
    check_relay_cycles_pre_reboot_flush();
}
