/* wizdrive_pico_fake.c -- a small fake Pico behind the REAL safety_cfg_store.c, safety_cfg_write.c and safety_cfg_http.c, plus the
 * executor/autotune/run-state calls the REAL start/stop handlers (dashboard_exec_http.c) make.
 *
 * The Pico model: one value + "set" flag per parameter of the store's own table (SAFETY_CFG_PARAM_TABLE). Every field starts UNSET
 * (a blank safety processor). SET_PARAM stages, COMMIT_CONFIG applies the staged set, the config-page reply serves the table, the
 * config CRC changes with the content. Modelled on the real SaftyFW rules (config_params.c): ct_topology is derived from the zone CT
 * channel map when all three are set, and a zone whose effective channel moves loses its stored normal current
 * (config_params_finalize_i_normal_a_invalidation); heat is refused until every required field is set (commissioning_gate.c).
 * NOT modelled: the real Pico's range checks, the UART frames, the trip logic.
 * The executor is NOT the real one: profile_executor_run() applies the same readiness interlock the real run does and then
 * says "running"; a second start is refused as the real one documents (already running). The real executor's own refusals
 * (feasibility, PID constants, ramp limits) are not reproduced. */
#include "../drivers/safety/safety_cfg_store.c"
#include "readiness_gate.h"
#include "zones_config_accessors.h"
#include "zones_config_query.h"
#include "profile_executor.h"
#include "autotune_engine.h"
#include "run_state.h"
#include "witness_run_store.h"
#include "cone_table.h"
#include "estop_verification.h"
#include "kiln_io.h"
#include <math.h>
#include "kilnlink/kilnlink_set_param.h"
#include "kilnlink/kilnlink_commit_config_rejected.h"

static struct { bool set; kilnlink_param_value_t v; } s_pico[SAFETY_CFG_PARAM_COUNT];
static struct { bool has; kilnlink_param_value_t v; } s_staged[SAFETY_CFG_PARAM_COUNT];
static uint32_t s_diag = 5;
static bool s_inited;
/* A blank Pico: only the fields with no safe default read UNSET (SaftyFW/docs/CONFIG_REFERENCE.md sec 1); the rest carry a default. */
static bool unset_by_default(uint16_t id)
{
    return (id >= 0x0101 && id <= 0x0109) || id == 0x0204 || id == 0x030E || id == 0x0319 || (id >= 0x031A && id <= 0x031C) || (id >= 0x0320 && id <= 0x0322);
}
static void pico_init(void)
{
    if (s_inited) return;
    s_inited = true;
    for (int i = 0; i < (int)SAFETY_CFG_PARAM_COUNT; i++) s_pico[i].set = !unset_by_default(SAFETY_CFG_PARAM_TABLE[i].id);
}
static int idx_of_id(uint16_t id) { for (int i = 0; i < (int)SAFETY_CFG_PARAM_COUNT; i++) if (SAFETY_CFG_PARAM_TABLE[i].id == id) return i; return -1; }
static uint16_t pico_cfg_hash(void)
{
    pico_init();
    uint32_t h = 2166136261u;
    for (int i = 0; i < (int)SAFETY_CFG_PARAM_COUNT; i++) {
        uint32_t w = 0; memcpy(&w, &s_pico[i].v, sizeof(w) < sizeof(s_pico[i].v) ? sizeof(w) : sizeof(s_pico[i].v));
        h = (h ^ (uint32_t)s_pico[i].set) * 16777619u; h = (h ^ w) * 16777619u;
    }
    return (uint16_t)(h ^ (h >> 16));
}
/* the host front calls these two */
/* WIZ2-R2 M3: the link state the page sees. Real board: up and the peer version known once the link has come up;
 * a link that just re-established knows no peer version, so every value reads set:false and unset_reporting_reliable:false. */
static bool s_link_up = true, s_peer_known = true;
void wiz_pico_set_link(bool up, bool peer_known) { s_link_up = up; s_peer_known = peer_known; }
void wiz_pico_refetch(SafetyLinkClass *link) { (void)safety_cfg_store_refetch(link, pico_cfg_hash()); }
int wiz_pico_param_set(uint16_t id, float *v) { int i = idx_of_id(id); if (i < 0 || !s_pico[i].set) return 0; if (v) *v = s_pico[i].v.f32_val; return 1; }

esp_err_t safety_link_send_set_param(SafetyLinkClass *link, uint16_t id, uint8_t type, kilnlink_param_value_t value)
{
    (void)link; (void)type;
    pico_init();
    if (id == KILNLINK_SET_PARAM_DISCARD_STAGED_ID) { memset(s_staged, 0, sizeof(s_staged)); return ESP_OK; }
    int i = idx_of_id(id);
    if (i < 0) return ESP_FAIL;
    s_staged[i].has = true; s_staged[i].v = value;
    return ESP_OK;
}
/* effective channel of zone z: the stored map when all three are set, else all 2 when topology is summed, else the zone's own channel */
static void eff_map(uint8_t out[3])
{
    int m[3] = { idx_of_id(0x0320), idx_of_id(0x0321), idx_of_id(0x0322) }, t = idx_of_id(0x031F);
    bool all = s_pico[m[0]].set && s_pico[m[1]].set && s_pico[m[2]].set;
    for (int z = 0; z < 3; z++) out[z] = all ? s_pico[m[z]].v.u8_val : ((s_pico[t].set && s_pico[t].v.u8_val == 1) ? 2 : (uint8_t)z);
}
/* required fields all set (config_params_all_required_set): every field that starts unset, except the measured normal currents */
static const char *s_why_not = "";
bool wiz_pico_commissioned(void)
{
    pico_init();
    for (int i = 0; i < (int)SAFETY_CFG_PARAM_COUNT; i++) {
        uint16_t id = SAFETY_CFG_PARAM_TABLE[i].id;
        if (id >= 0x031A && id <= 0x031C) continue;
        if (id >= 0x0106 && id <= 0x0108) {   /* the CT -> relay map is asked only when CTs are fitted and read per zone */
            int ci = idx_of_id(0x0109), ti = idx_of_id(0x031F);
            bool fitted = s_pico[ci].set && s_pico[ci].v.u8_val == 1, summed = s_pico[ti].set && s_pico[ti].v.u8_val == 1;
            if (!fitted || summed) continue;
        }
        if (unset_by_default(id) && !s_pico[i].set) { s_why_not = SAFETY_CFG_PARAM_TABLE[i].name; return false; }
    }
    return true;
}
static esp_err_t commit(uint16_t *pid, uint8_t *reason, bool *rej)
{
    pico_init();
    uint8_t before[3]; eff_map(before);
    for (int i = 0; i < (int)SAFETY_CFG_PARAM_COUNT; i++) if (s_staged[i].has) { s_pico[i].set = true; s_pico[i].v = s_staged[i].v; }
    {
        int m[3] = { idx_of_id(0x0320), idx_of_id(0x0321), idx_of_id(0x0322) }, t = idx_of_id(0x031F);
        if (s_pico[m[0]].set && s_pico[m[1]].set && s_pico[m[2]].set) {   /* the topology is derived from a complete map */
            s_pico[t].set = true; s_pico[t].v.u8_val = (s_pico[m[0]].v.u8_val == 2 && s_pico[m[1]].v.u8_val == 2 && s_pico[m[2]].v.u8_val == 2) ? 1 : 0;
        }
        uint8_t after[3]; eff_map(after);
        for (int z = 0; z < 3; z++) if (before[z] != after[z]) { int n = idx_of_id((uint16_t)(0x031A + z)); s_pico[n].set = false; memset(&s_pico[n].v, 0, sizeof(s_pico[n].v)); }
    }
    memset(s_staged, 0, sizeof(s_staged));
    s_diag++;
    if (rej) *rej = false;
    if (pid) *pid = KILNLINK_COMMIT_CONFIG_REJECTED_NO_PARAM_ID;
    if (reason) *reason = 0;
    return ESP_OK;
}
esp_err_t safety_link_send_commit_config(SafetyLinkClass *l, uint16_t *p, uint8_t *r, bool *rej) { (void)l; return commit(p, r, rej); }
esp_err_t safety_link_send_apply_config_volatile(SafetyLinkClass *l, uint16_t *p, uint8_t *r, bool *rej) { (void)l; return commit(p, r, rej); }
esp_err_t safety_link_get_config_page(SafetyLinkClass *link, uint8_t page, kilnlink_config_page_t *out)
{
    (void)link;
    pico_init();
    memset(out, 0, sizeof(*out));
    const int per = 20;
    int from = page * per, to = from + per;
    if (to > (int)SAFETY_CFG_PARAM_COUNT) to = (int)SAFETY_CFG_PARAM_COUNT;
    out->page_index = page;
    for (int i = from; i < to; i++) {
        kilnlink_config_page_entry_t *e = &out->entries[out->entry_count++];
        e->param_id = SAFETY_CFG_PARAM_TABLE[i].id; e->type = SAFETY_CFG_PARAM_TABLE[i].type; e->value = s_pico[i].v; e->set = s_pico[i].set;
    }
    out->more = to < (int)SAFETY_CFG_PARAM_COUNT;
    return ESP_OK;
}
void safety_link_clear_stashed_config_page(SafetyLinkClass *link) { (void)link; }
esp_err_t safety_link_get_diag_flags(SafetyLinkClass *link, bool *ever, uint8_t *flags, uint32_t *applied)
{ (void)link; if (ever) *ever = true; if (flags) *flags = 0; if (applied) *applied = s_diag++; return ESP_OK; }
esp_err_t safety_link_get_status(SafetyLinkClass *link, safety_link_status_t *out) { (void)link; if (out) { memset(out, 0, sizeof(*out)); out->link_up = s_link_up; out->diag_ever_received = s_link_up; /* the real board sends its diagnostics once the link is up: the page's "commissioned" follows */ } return ESP_OK; }
uint32_t safety_link_get_fault_sources(SafetyLinkClass *link) { (void)link; return 0; }
esp_err_t safety_link_get_fault_edges(SafetyLinkClass *link, safety_fault_edge_snapshot_t *out) { (void)link; if (out) memset(out, 0, sizeof(*out)); return ESP_OK; }
esp_err_t safety_link_get_peer_build_status(SafetyLinkClass *link, bool *known, bool *dirty, uint8_t *cb, uint8_t *cl, uint8_t *db, uint8_t *dl, uint8_t *cv, uint16_t *crc)
{
    (void)link; (void)cb; (void)db;
    if (known) *known = true; if (dirty) *dirty = false; if (cl) *cl = 0; if (dl) *dl = 0; if (cv) *cv = 1; if (crc) *crc = pico_cfg_hash();
    return ESP_OK;
}
esp_err_t safety_link_get_peer_version_status(SafetyLinkClass *link, bool *known, bool *ok, uint16_t *proto, uint16_t *minc)
{ (void)link; if (known) *known = s_peer_known; if (ok) *ok = s_peer_known; if (proto) *proto = s_peer_known ? 17 : 0; if (minc) *minc = 17; return ESP_OK; }
void safety_link_note_commit_acked(SafetyLinkClass *link) { (void)link; }
void safety_link_note_cfg_readback_owed(SafetyLinkClass *link) { (void)link; }
bool safety_link_take_stashed_commit_rejected(SafetyLinkClass *link, uint16_t *p, uint8_t *r) { (void)link; (void)p; (void)r; return false; }
esp_err_t safety_link_send_ct_auto_zero_begin(SafetyLinkClass *link, uint8_t ch) { (void)link; (void)ch; return ESP_OK; }
esp_err_t safety_link_get_ct_auto_zero_status(SafetyLinkClass *link, kilnlink_ct_auto_zero_status_t *o) { (void)link; if (o) memset(o, 0, sizeof(*o)); return ESP_OK; }
esp_err_t safety_link_send_clear_trip(SafetyLinkClass *link) { (void)link; return ESP_OK; }
esp_err_t safety_link_send_test_trip(SafetyLinkClass *link, safety_link_test_trip_outcome_t *o, uint8_t *seq) { (void)link; (void)o; (void)seq; return ESP_FAIL; }
esp_err_t estop_verification_clear(void) { return ESP_OK; }
uint8_t kiln_io_get_relay_shadow(const kiln_io_t *io) { (void)io; return 0; }
uint32_t kiln_io_relays_off_ms(const kiln_io_t *io) { (void)io; return 60000u; }

/* ---- executor side: idle board; the start applies the readiness interlock, then runs ---- */
static bool s_running; static uint8_t s_run_id;
size_t persist_scratch_test_fail_size = 0; int persist_scratch_test_fail_nth = 0; int persist_scratch_test_seen = 0;
void profile_executor_get_status(profile_exec_status_t *out) { memset(out, 0, sizeof(*out)); if (s_running) { out->state = PROFILE_EXEC_RUNNING; out->profile_id = s_run_id; } }
const char *profile_executor_start_refusal_item(void) { return NULL; }
void profile_executor_start_refusal_clear(void) {}
bool kiln_cfg_swap_zone_edits_at_risk(void) { return false; } /* no kiln change is running */
bool profile_executor_run(uint8_t id, char *err, size_t cap)
{
    if (s_running) { snprintf(err, cap, "refused -- a profile is already running"); return false; }
    char why[160] = "";
    if (readiness_gate_refuses_start(why, sizeof(why), NULL)) { snprintf(err, cap, "%s", why); return false; }
    /* the real safety processor refuses to energize until it is commissioned (commissioning_gate.c); readiness does not say so */
    if (!wiz_pico_commissioned()) { snprintf(err, cap, "the safety processor is not commissioned (%s is not set), it refuses heat", s_why_not); return false; }
    /* The executor's own refusal (profile_executor_run.c): a profile whose every zone is at control mode OFF would heat nothing.
     * Same wording, same rule, over the configured zones (the drive's profile covers all of them). */
    uint8_t heating = 0, n = zones_config_get_thermo_count();
    for (uint8_t zi = 0; zi < n; zi++) {
        zone_control_mode_t m = ZONE_CONTROL_MODE_OFF;
        zones_config_get_control_mode(zi, &m);
        if (m != ZONE_CONTROL_MODE_OFF) heating++;
    }
    if (heating == 0) {
        snprintf(err, cap, "every zone in this profile is set to control mode OFF -- nothing would heat. Pick bang-bang or PID in Settings > Zones.");
        return false;
    }
    s_running = true; s_run_id = id; return true;
}
void profile_executor_halt(void) { s_running = false; }
bool profile_executor_weld_end_cancel(void) { return false; } /* no firing just ended here */
bool profile_executor_pause(void) { return s_running; }
bool profile_executor_resume(void) { return s_running; }
bool profile_executor_resume_refusal(char *o, size_t c) { if (c) o[0] = 0; return false; }
bool profile_executor_state_is_faulted(void) { return false; }
size_t profile_executor_get_firing_history(uint8_t id, profile_firing_run_record_t *o, size_t m) { (void)id; (void)o; (void)m; return 0; }
size_t profile_executor_get_history(profile_history_entry_t *o, size_t s, size_t m) { (void)o; (void)s; (void)m; return 0; }
size_t profile_executor_get_run_kinds_json(char *b, size_t c) { if (c < 3) return 0; memcpy(b, "[]", 3); return 2; }
bool profile_executor_get_trim_drop(uint8_t *m, uint8_t *w, uint8_t *z) { if (m) *m = 0; if (w) *w = 0; if (z) *z = 0; return false; }
void profile_executor_get_weak_release(profile_exec_weak_release_t *o) { memset(o, 0, sizeof(*o)); }
bool profile_executor_get_defer_estimate(float *r, float *p, float *t) { (void)r; (void)p; (void)t; return false; } /* no deferral in the fake executor */
static uint8_t s_limit_h = 36; /* TIMELIMIT: the longest firing, told by cooling_cfg.c through settings_http.c */
void profile_executor_set_run_limit_h(uint8_t h) { s_limit_h = h; }
uint8_t profile_executor_run_limit_h(void) { return s_limit_h; }
bool profile_executor_run_limit_refuses(uint8_t h) { (void)h; return false; }
int64_t profile_executor_start_plan_s(const profile_t *p) { (void)p; return -1; } /* LEFTOVERS-1: not known, the fake executor reads no thermocouple */
bool profile_executor_kiln_log_snapshot(ktl_snapshot_t *o) { (void)o; return false; }
bool autotune_engine_is_active(void) { return false; }
bool autotune_engine_is_active_unlocked(void) { return false; }
bool autotune_engine_allzones_active(void) { return false; }
bool autotune_engine_allzones_active_unlocked(void) { return false; }
void autotune_engine_abort_operator(const char *r) { (void)r; }
float autotune_engine_get_est_remaining_s(void) { return -1.0f; }
void autotune_engine_get_hold_times_s(uint32_t *a, uint32_t *b) { *a = 0; *b = 0; }
float autotune_engine_get_test_c(void) { return (float)NAN; }
bool autotune_engine_get_warmup_hold(void) { return false; }
bool danger_mode_blocks_start(void) { return false; }
bool watchdog_cfg_panic_disabled(void) { return false; }
bool run_state_acknowledge(void) { return true; }
bool run_state_boot_finish_short(uint8_t *a, uint8_t *b) { (void)a; (void)b; return false; }
bool run_state_boot_record_interrupted(void) { return false; }
bool run_state_get_boot_record(run_state_record_t *o) { (void)o; return false; }
const char *run_state_phase_name(uint8_t p) { (void)p; return "?"; }
bool witness_run_ring_find(const witness_run_ring_t *r, uint8_t p, uint32_t s, witness_tc_sum_t *o) { (void)r; (void)p; (void)s; (void)o; return false; }
size_t witness_run_store_items_json(const witness_tc_sum_t *r, char *o, size_t c) { (void)r; if (c) o[0] = 0; return 0; }
witness_run_ring_t *witness_run_store_load(void) { return NULL; }
int cone_table_count(void) { return 0; }
const cone_table_entry_t *cone_table_get(int i) { (void)i; return NULL; }
const uint8_t safety_commissioning_page_html_gz_start[1] = {0};
const uint8_t safety_commissioning_page_html_gz_end[1] = {0};
