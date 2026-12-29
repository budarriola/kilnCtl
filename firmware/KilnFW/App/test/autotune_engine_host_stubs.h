// Host stubs for App/drivers/control/autotune_engine*.c, shared by test_autotune_engine_prestart.c and
// sim_autotune_engine.c (AUTOTUNE_ALL_ZONES.md E2; extracted verbatim from the prestart test, which
// keeps its own tests). Include AFTER the five engine .c files (they define s_at/TAG) in ONE translation unit.
// A includer that supplies its own MAX31856_read_all / relay-mask write defines AT_HOST_STUBS_OWN_THERMO_READ /
// AT_HOST_STUBS_OWN_RELAY_WRITE first. Needs test_common.h's g_test_stub_lock_depth.
#ifndef AUTOTUNE_ENGINE_HOST_STUBS_H
#define AUTOTUNE_ENGINE_HOST_STUBS_H

// ---------------------------------------------------------------------------
// Stub bodies for every extern symbol autotune_engine.c references that
// isn't linked in for real (see build_host_tests.ps1 for this executable).
// None of these is ever actually invoked by the tests below -- every call
// site sits behind the s_at.lock == NULL guard under test -- but the whole
// translation unit must still link.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// STEPPING-loop guard-coverage tests (autotune_engine_tick_locked()) below
// need a controllable channel-0 reading instead of this stub's original
// unconditional ESP_FAIL/count=0 -- see run_stepping_ticks() and the tests
// that call it. Defaults (sensor ok, 0.0C) are inert for every OTHER test in
// this file: none of them ever reaches this code path (see the file header
// comment), so nothing about the prestart tests above changes.
// ---------------------------------------------------------------------------
static float s_stub_ch0_temp_c = 0.0f;
static bool  s_stub_ch0_ok = true;
// Channel 0's own cold-junction reading -- split out from the hardcoded
// 25.0C every pre-existing test in this file implicitly relies on (none of
// them reads step_ambient_c) so the readiness-check tests below can force
// "no CJ this tick" (NAN) without disturbing anything else. Reset to 25.0f
// by every test that cares (see reset_extra_channel_stubs()).
static float s_stub_ch0_cj_c = 25.0f;

// Extra (non-zone-0) channels the readiness check needs to see a hot or
// drifting NEIGHBOUR zone -- see check_thermal_readiness_locked()'s own
// comment in autotune_engine.c. Channel 0 is untouched above; these are
// appended to MAX31856_read_all()'s report only for channels named in
// s_stub_extra_ch_mask, so every pre-existing test in this file (which
// never sets this mask) gets out_count == 1 exactly as before -- not a
// behavior change for them.
static float s_stub_extra_ch_temp_c[MAX31856_CHANNEL_COUNT];
static bool  s_stub_extra_ch_ok[MAX31856_CHANNEL_COUNT];
static uint8_t s_stub_extra_ch_mask = 0;

static void reset_extra_channel_stubs(void)
{
    s_stub_ch0_cj_c = 25.0f;
    memset(s_stub_extra_ch_temp_c, 0, sizeof(s_stub_extra_ch_temp_c));
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) s_stub_extra_ch_ok[z] = true;
    s_stub_extra_ch_mask = 0;
}

// 2026-09-24 regression guard companion to profile_executor's own
// s_test_max31856_max_lock_depth_seen (test_profile_executor_prestart.c):
// g_test_stub_lock_depth (stubs/freertos/semphr.h) is a single process-wide
// xSemaphoreTake/Give nesting counter. Recording the highest depth seen
// during any MAX31856_read_all() call here lets a test prove
// thermo_channels_read() -- the one shared read-and-filter helper both
// profile_executor.c's executor_task_entry() and this file's task_entry()
// now call BEFORE taking their own module lock -- never observes a nonzero
// depth when called via autotune_engine's path.
static int s_test_max31856_max_lock_depth_seen = -1;
static void (*s_stub_thermo_read_hook)(void) = NULL; /* OLDTUNE-D: run once at the next live read, to inject a start that raced the idle check */

// Forward declarations: called from run_test_autotune_engine_prestart()
// (defined earlier in this file) but defined near the bottom, next to the
// other source-scan test helpers.

#ifndef AT_HOST_STUBS_OWN_THERMO_READ
esp_err_t MAX31856_read_all(MAX31856BusClass *bus, MAX31856Reading *out, size_t max_readings, size_t *out_count)
{
    (void)bus;
    if (s_stub_thermo_read_hook) {
        void (*hook)(void) = s_stub_thermo_read_hook;
        s_stub_thermo_read_hook = NULL;
        hook();
    }
    if (s_test_max31856_max_lock_depth_seen < g_test_stub_lock_depth) {
        s_test_max31856_max_lock_depth_seen = g_test_stub_lock_depth;
    }
    size_t n = 0;
    if (max_readings >= 1) {
        memset(&out[n], 0, sizeof(out[n]));
        out[n].channel = 0;
        out[n].spi_failed = !s_stub_ch0_ok;
        out[n].fault_status = 0;
        out[n].tc_temperature_c = s_stub_ch0_ok ? s_stub_ch0_temp_c : NAN;
        out[n].cj_temperature_c = s_stub_ch0_cj_c;
        n++;
    }
    for (uint8_t z = 1; z < MAX31856_CHANNEL_COUNT && n < max_readings; z++) {
        if (!(s_stub_extra_ch_mask & (1u << z))) continue;
        memset(&out[n], 0, sizeof(out[n]));
        out[n].channel = z;
        out[n].spi_failed = !s_stub_extra_ch_ok[z];
        out[n].fault_status = 0;
        out[n].tc_temperature_c = s_stub_extra_ch_ok[z] ? s_stub_extra_ch_temp_c[z] : NAN;
        out[n].cj_temperature_c = 25.0f; /* only channel s_at.zone_index's cj is ever consumed */
        n++;
    }
    if (out_count) *out_count = n;
    return ESP_OK;
}
#endif

#ifndef AT_HOST_STUBS_OWN_RELAY_WRITE
/* E3o: every relay-mask command the engine sent (the relay phase writes one per tick): the count, the union of the masks ever written (an excluded
 * zone's bit must never be in it), the last mask / value and the relays now on. */
static unsigned s_stub_relay_writes = 0;
static uint8_t s_stub_relay_mask_ever = 0, s_stub_relay_state = 0, s_stub_relay_last_mask = 0, s_stub_relay_last_value = 0;
static bool s_stub_relay_write_fail = false; /* OLDTUNE-R1 L6: every write answers ESP_FAIL and changes nothing */
static uint32_t s_stub_relay_edges[8]; /* RELAYREC: stands in for the recorder in kiln_io.c: one count per relay whose state changed */
static void reset_relay_write_recorder(void)
{
    s_stub_relay_writes = 0;
    s_stub_relay_mask_ever = s_stub_relay_state = s_stub_relay_last_mask = s_stub_relay_last_value = 0;
    memset(s_stub_relay_edges, 0, sizeof(s_stub_relay_edges));
    s_stub_relay_write_fail = false;
}
esp_err_t kiln_io_owner_command_set_relay_mask_authorized(uint8_t mask, uint8_t value)
{
    s_stub_relay_writes++;
    if (s_stub_relay_write_fail) return ESP_FAIL;
    s_stub_relay_mask_ever = (uint8_t)(s_stub_relay_mask_ever | mask);
    s_stub_relay_last_mask = mask;
    s_stub_relay_last_value = value;
    uint8_t before = s_stub_relay_state;
    s_stub_relay_state = (uint8_t)((s_stub_relay_state & ~mask) | (value & mask));
    for (unsigned r = 0; r < 8u; r++) if ((before ^ s_stub_relay_state) & (1u << r)) s_stub_relay_edges[r]++;
    return ESP_OK;
}
#endif
static uint32_t g_at_fake_off_epoch = 0;
static int g_at_stale_on_drops = 0;
uint32_t kiln_io_relay_off_epoch(void) { return g_at_fake_off_epoch; }
esp_err_t kiln_io_owner_command_set_relay_mask_authorized_since(uint8_t mask, uint8_t value, uint32_t since_epoch)
{
    if (since_epoch != g_at_fake_off_epoch && value != 0) {
        g_at_stale_on_drops++;
        return ESP_ERR_INVALID_STATE; /* stale ON dropped, as the real owner does */
    }
    return kiln_io_owner_command_set_relay_mask_authorized(mask, value);
}

static int s_heat_zone_claim_begin_calls;
static bool s_test_update_claim_after_heat_claim = false; /* MED-1 (review 3) */
static bool s_test_update_in_flight = false; /* E3f: an update is running before the start (the early check) */
bool ota_http_heat_blocked_by_update(char *reason_out, size_t reason_cap)
{
    if (reason_out && reason_cap) reason_out[0] = '\0';
    if (s_test_update_in_flight) {
        if (reason_out && reason_cap) snprintf(reason_out, reason_cap, "update in progress");
        return true;
    }
    if (s_test_update_claim_after_heat_claim && s_heat_zone_claim_begin_calls > 0) {
        if (reason_out && reason_cap) snprintf(reason_out, reason_cap, "update in progress");
        return true;
    }
    return false;
}

// Q3: adaptive_tune_clear_ki_baseline() -- autotune_engine.c's accept path
// now calls this (see the former one-zone accept's own comment) once a
// result's gains have been committed, so the Ki-diagnosis module's
// cumulative bound re-latches against the fresh result instead of staying
// capped forever against a stale one. This file does not link adaptive_
// tune.c at all (it is a big, separately-tested module in its own right --
// see test_adaptive_tune.c, which is where adaptive_tune_clear_ki_baseline()
// itself is actually exercised), so a no-op fake is all this file needs to
// LINK -- but S6 (2026-09-01 audit of ae5905f) found that "no-op fake" had
// drifted into "unasserted fake": nothing here ever recorded that the call
// actually happened, so deleting autotune_engine.c's call to this function
// entirely left the whole suite green. Now counts calls (and the last zone
// index passed) so test_accept_succeeds_end_to_end_regardless_of_last_
// sample_quantization_dither() below can assert the wiring, not just that
// linking succeeds.
int    g_clear_ki_baseline_calls = 0;
uint8_t g_clear_ki_baseline_last_zone = 0xFF;
void adaptive_tune_clear_ki_baseline(uint8_t zone_index)
{
    g_clear_ki_baseline_calls++;
    g_clear_ki_baseline_last_zone = zone_index;
}

/* ELEMENT_AGING C6: the former one-zone accept switches adaptive tune on for a zone's FIRST accepted STEP
 * model. Prior-model stub (k_dc 0 = no model) plus enable-flag fakes with a call counter. */
static float s_stub_prior_model_k_dc = 0.0f;
static float s_stub_model_dead_s = 5.0f; /* L2: the stored dead time */
static float s_stub_model_tau_s = 100.0f; /* A0a: the stored model tau the probe fast-path test reads (0 = none) */
/* C1: provenance stub (default ISOLATED = pre-C1 behaviour); the *_and_pid_checked stub records what was written. */
static uint8_t s_c1_model_source[8] = {1, 1, 1, 1, 1, 1, 1, 1};
bool zones_config_get_model_source(uint8_t zone_index, uint8_t *out_source)
{
    if (!out_source || zone_index >= 8) return false;
    *out_source = s_c1_model_source[zone_index];
    return true;
}
bool zones_config_get_model(uint8_t zone_index, float *out_k_dc, float *out_tau_s, float *out_dead_time_s)
{
    (void)zone_index;
    if (out_k_dc) *out_k_dc = s_stub_prior_model_k_dc;
    if (out_tau_s) *out_tau_s = s_stub_model_tau_s;
    if (out_dead_time_s) *out_dead_time_s = s_stub_model_dead_s;
    return true;
}
static bool s_stub_adaptive_enabled[MAX31856_CHANNEL_COUNT];
static int s_stub_adaptive_set_enabled_calls = 0;
bool adaptive_tune_get_enabled(uint8_t zone_index)
{
    return zone_index < MAX31856_CHANNEL_COUNT && s_stub_adaptive_enabled[zone_index];
}
bool adaptive_tune_set_enabled(uint8_t zone_index, bool enabled)
{
    s_stub_adaptive_set_enabled_calls++;
    if (zone_index < MAX31856_CHANNEL_COUNT) s_stub_adaptive_enabled[zone_index] = enabled;
    return true;
}

bool profile_executor_run(uint8_t profile_id, char *err_msg, size_t err_cap)
{
    (void)profile_id;
    if (err_msg && err_cap) err_msg[0] = '\0';
    return false;
}

/* E3k: the executor's autotune API, as a programmable stub for the engine's own tests (the engine calls
 * profile_executor_run_autotune / _at_snapshot / _at_stop_for_handover / _at_end_hold / _at_set_rate / _at_board_lock_set
 * / profile_executor_halt). A includer with a real or fake executor (sim_autotune_fake_exec.c) defines
 * AT_HOST_STUBS_OWN_AT_EXEC first. Every call asserts the engine lock is NOT held (the E3h LOCKING rule). */
#ifndef AT_HOST_STUBS_OWN_AT_EXEC
static bool s_stub_at_run_abort_inside = false;          /* E6b: an operator abort lands while the executor start runs (the claim window) */
static bool s_stub_at_run_ok = false;                    /* result of profile_executor_run_autotune */
static unsigned s_stub_at_run_calls = 0;
static profile_exec_at_snapshot_t s_stub_at_snap;        /* what the next snapshot returns */
static bool s_stub_at_snap_ok = false;
static unsigned s_stub_at_stop_calls = 0, s_stub_at_halt_calls = 0, s_stub_at_end_hold_calls = 0, s_stub_at_set_rate_calls = 0;
static bool s_stub_at_stop_ok = true;
static unsigned s_stub_at_end_hold_refuse = 0; /* the next N end_hold calls are refused (not dwelling that tick) */
static unsigned s_stub_at_hold_now_calls = 0, s_stub_at_hold_now_refuse = 0; /* E3l: hold_now calls / the next N refused */
static float s_stub_at_hold_now_t = NAN;
static uint8_t s_stub_aux_mask = 0u;
static bool s_stub_at_board_lock = false;
static float s_stub_at_last_rate = 0.0f;
static profile_t s_stub_at_prof;                         /* the last profile / cfg handed to the executor */
static profile_exec_at_cfg_t s_stub_at_cfg;
static void reset_at_exec_stub(void)
{
    s_stub_at_run_ok = false;
    s_stub_at_run_abort_inside = false;
    s_stub_at_run_calls = s_stub_at_stop_calls = s_stub_at_halt_calls = s_stub_at_end_hold_calls = s_stub_at_set_rate_calls = 0;
    memset(&s_stub_at_snap, 0, sizeof(s_stub_at_snap));
    s_stub_at_snap_ok = false;
    s_stub_at_stop_ok = true;
    s_stub_at_end_hold_refuse = 0;
    s_stub_at_hold_now_calls = s_stub_at_hold_now_refuse = 0;
    s_stub_at_hold_now_t = NAN;
    s_stub_aux_mask = 0u;
    s_stub_at_board_lock = false;
    s_stub_at_last_rate = 0.0f;
}
bool profile_executor_run_autotune(const profile_t *prof, const profile_exec_at_cfg_t *cfg, char *err_msg, size_t err_cap)
{
    TEST_CHECK(g_test_stub_lock_depth == 0, "the executor autotune start is called with no engine lock held");
    s_stub_at_run_calls++;
    if (s_stub_at_run_abort_inside) autotune_engine_abort_operator("aborted inside the claim window");
    if (prof) s_stub_at_prof = *prof;
    if (cfg) s_stub_at_cfg = *cfg;
    if (!s_stub_at_run_ok) {
        if (err_msg && err_cap) snprintf(err_msg, err_cap, "all-zones autotune is not available (stub executor)");
        return false;
    }
    s_stub_at_board_lock = true;
    return true;
}
uint8_t g_stub_tcn_marked; /* TCNOISE: zones the engine's relay-phase detector told the executor about */
void profile_executor_tcnoise_mark(uint8_t zi) { if (zi < 8u) g_stub_tcn_marked = (uint8_t)(g_stub_tcn_marked | (1u << zi)); }
static int s_stub_snap_abort = 0; /* LOW-3: 1 = an operator Stop, 2 = a fault abort lands DURING the next snapshot read (one shot): the tick's earlier read of the request is stale */
bool profile_executor_at_snapshot(profile_exec_at_snapshot_t *out)
{
    TEST_CHECK(g_test_stub_lock_depth == 0, "the executor snapshot is taken with no engine lock held");
    if (s_stub_snap_abort != 0) {
        const int which = s_stub_snap_abort;
        s_stub_snap_abort = 0;
        if (which == 1) autotune_engine_abort_operator("stopped by the operator");
        else autotune_engine_abort("a fault abort");
    }
    if (!out) return false;
    *out = s_stub_at_snap;
    if (!s_stub_at_snap_ok) memset(out, 0, sizeof(*out));
    return s_stub_at_snap_ok;
}
bool profile_executor_at_stop_for_handover(void)
{
    TEST_CHECK(g_test_stub_lock_depth == 0, "stop_for_handover is called with no engine lock held");
    s_stub_at_stop_calls++;
    return s_stub_at_stop_ok;
}
static unsigned s_stub_at_hb_calls = 0; /* E3o (M1): relay-phase heartbeats */
void profile_executor_at_engine_heartbeat(void) { s_stub_at_hb_calls++; }
/* atrelayct: guard 3 CT evidence seam of the executor (profile_executor_at_g3_*). A test installs s_stub_g3_hook to script gin->ct_* per zone and tick;
 * with no hook the evidence stays absent (the zero input), as before. The counters prove the engine asks once per tick and once per zone. */
typedef void (*stub_g3_fn)(thermal_guard_input_t *gin, uint8_t zi, bool relay_on, float dt_s);
static stub_g3_fn s_stub_g3_hook = NULL;
static unsigned s_stub_g3_refresh_calls = 0, s_stub_g3_evidence_calls = 0, s_stub_g3_begin_calls = 0;
static uint8_t s_stub_g3_begin_mask = 0u;
static bool s_stub_g3_begin_carry = false;
static bool s_stub_g3_last_relay_on = false;
void profile_executor_at_g3_phase_begin(uint8_t zone_mask, bool carry) { s_stub_g3_begin_calls++; s_stub_g3_begin_mask = zone_mask; s_stub_g3_begin_carry = carry; }
void profile_executor_at_g3_refresh(void) { s_stub_g3_refresh_calls++; }
void profile_executor_at_g3_evidence(thermal_guard_input_t *gin, uint8_t zi, bool relay_on, float dt_s)
{
    s_stub_g3_evidence_calls++;
    s_stub_g3_last_relay_on = relay_on;
    if (s_stub_g3_hook) s_stub_g3_hook(gin, zi, relay_on, dt_s);
}
static uint8_t s_stub_at_relay_mask = 0u;
static float s_stub_at_relay_c = 0.0f;
void profile_executor_at_set_relay_zones(uint8_t zone_mask, float t_test_c) { s_stub_at_relay_mask = zone_mask; s_stub_at_relay_c = t_test_c; }
bool profile_executor_at_end_hold(void)
{
    TEST_CHECK(g_test_stub_lock_depth == 0, "end_hold is called with no engine lock held");
    s_stub_at_end_hold_calls++;
    if (s_stub_at_end_hold_refuse > 0) { s_stub_at_end_hold_refuse--; return false; }
    return true;
}
bool profile_executor_at_set_rate(float r)
{
    TEST_CHECK(g_test_stub_lock_depth == 0, "set_rate is called with no engine lock held");
    s_stub_at_set_rate_calls++;
    s_stub_at_last_rate = r;
    return true;
}
bool profile_executor_at_hold_now(float t_c)
{
    TEST_CHECK(g_test_stub_lock_depth == 0, "hold_now is called with no engine lock held");
    s_stub_at_hold_now_calls++;
    if (s_stub_at_hold_now_refuse > 0) { s_stub_at_hold_now_refuse--; return false; }
    s_stub_at_hold_now_t = t_c;
    return true;
}
uint8_t profile_executor_aux_claim_mask(void) { return s_stub_aux_mask; }
bool profile_executor_at_board_lock(void) { return s_stub_at_board_lock; }
void profile_executor_at_board_lock_set(bool on)
{
    TEST_CHECK(g_test_stub_lock_depth == 0, "board_lock_set is called with no engine lock held");
    s_stub_at_board_lock = on;
}
static bool s_stub_halt_aborts = false; /* E3o: like production, halt() asks a live all-zones engine to abort */
void autotune_engine_abort(const char *reason);
void autotune_engine_abort_operator(const char *reason);
void profile_executor_halt(void)
{
    TEST_CHECK(g_test_stub_lock_depth == 0, "halt is called with no engine lock held");
    if (s_stub_halt_aborts) autotune_engine_abort_operator("stopped by the operator");
    s_stub_at_halt_calls++;
    s_stub_at_board_lock = false;
}
#endif /* AT_HOST_STUBS_OWN_AT_EXEC */

// Configurable per-test (default all-false, matching the old hardcoded
// behavior for every pre-existing test in this file) -- see the review
// blocker 1 tests below, the first to need a specific OTHER zone reporting
// active.
static bool s_stub_zone_active[MAX31856_CHANNEL_COUNT];
bool profile_executor_zone_is_active(uint8_t zone_index)
{
    return (zone_index < MAX31856_CHANNEL_COUNT) ? s_stub_zone_active[zone_index] : false;
}

/* Owner decision 2026-10-08: the former one-zone accept consults the system
 * mode gate; these let a test pretend a firing/autotune run is active. */
static bool s_stub_profile_running = false;
static bool s_stub_autotune_running = false;
/* TOCTOU hook: when >= 0, the Nth call (0-based) and later report a profile
 * running, simulating a start landing between the gate snapshot and writes. */
static int s_stub_heat_flip_at_call = -1;
static int s_stub_heat_calls = 0;
/* CFGOWN: the zones batch owner is not under test here (see test_backup_real_stores.c); the others' refusal is "none". */
bool zones_config_batch_begin(void) { return true; }
void zones_config_batch_end(void) {}
bool zones_config_batch_refuses_writer(void) { return false; }
void relay_authority_heat_run_active(bool *profile_running_out, bool *autotune_running_out)
{
    if (s_stub_heat_flip_at_call >= 0 && s_stub_heat_calls++ >= s_stub_heat_flip_at_call) {
        s_stub_profile_running = true;
    }
    if (profile_running_out) *profile_running_out = s_stub_profile_running;
    if (autotune_running_out) *autotune_running_out = s_stub_autotune_running;
}

/* LINKSIL: relay_authority.h now names a version mismatch through this accessor; no link here, so no peer.  */
esp_err_t safety_link_get_peer_version_status(SafetyLinkClass *link, bool *out_known, bool *out_compatible,
                                              uint16_t *out_peer_protocol, uint16_t *out_peer_min_compatible)
{
    (void)link; (void)out_known; (void)out_compatible; (void)out_peer_protocol; (void)out_peer_min_compatible;
    return ESP_FAIL;
}

/* When set, the stub reproduces relay_authority.c's real relay_authority_on_blocked()
 * body (NULL link -> APP source; otherwise blocked iff the link's fault_sources != 0,
 * and an uninitialised link reads 0 -- safety_link_get_fault_sources()). Kept in step by
 * hand with drivers/owners/relay_authority.c relay_authority_on_blocked(). DRIFT NOTE (sweep
 * INFO-5): linking the real function would pull relay_authority.c's own dependencies into this
 * executable, so it is not linked; instead, any change to the real function's semantics
 * (NULL link, uninitialised link, nonzero fault_sources) must be mirrored here, and the real
 * semantics are exercised in the "safety_link" host-test executable (test_safety_link_compile.c
 * #includes relay_authority.c; build_host_tests.ps1), though only with a live link and fault
 * sources -- the NULL-link (APP source) and uninitialised-link branches mirrored here are not
 * pinned there. */
static bool s_stub_blocked_real_semantics = false;
bool relay_authority_on_blocked(SafetyLinkClass *safety, uint32_t *out_sources)
{
    if (s_stub_blocked_real_semantics) {
        if (!safety) {
            if (out_sources) *out_sources = SAFETY_FAULT_SRC_APP;
            return true;
        }
        uint32_t src = safety->initialized ? safety->fault_sources : 0u;
        if (out_sources) *out_sources = src;
        return src != 0u;
    }
    if (out_sources) *out_sources = 0;
    return false;
}

/* LD-01: autotune_begin_run_locked() now also requires safety_link_get_status() link_up
 * (relay_authority_start_blocked(), the REAL inline helper from relay_authority.h).
 * Default: link up; modes 1/2 = never-up / uninitialised. */
static int s_stub_link_mode = 0;
esp_err_t safety_link_get_status(SafetyLinkClass *link, safety_link_status_t *out)
{
    (void)link;
    /* LOW-1 (REVIEW_LD01_WWFIX): like the real function, leave *out as garbage that LOOKS link-up on an
     * error return, so a caller that ignores the return code reads link_up and starts. */
    if (s_stub_link_mode >= 2 && s_stub_link_mode != 5 && s_stub_link_mode != 6) {
        if (out) memset(out, 0xFF, sizeof(*out));
        return s_stub_link_mode == 2 ? ESP_ERR_INVALID_STATE : ESP_FAIL;
    }
    if (out) memset(out, 0, sizeof(*out));
    if (out) out->link_up = (s_stub_link_mode == 0 || s_stub_link_mode == 5 || s_stub_link_mode == 6);
    if (out && s_stub_link_mode == 6) out->tc_fault = THERMO_FAULT_OPEN; /* AT-24: own TC faulted */
    /* F5HOLDERFX4: start also needs a DIAG received since the Pico's last reboot and fresh; a link-up board
     * in this stub has one (state 0 is not TRIPPED). */
    if (out && (s_stub_link_mode == 0 || s_stub_link_mode == 5 || s_stub_link_mode == 6)) {
        out->diag_ever_received = true;
        out->diag_since_reboot = true;
        out->diag_state = SAFETY_LINK_DIAG_STATE_ARMED;
        /* mode 5: link up but the DIAG is one tick past fresh -> start must refuse. */
        out->diag_frame_age_ms = (s_stub_link_mode == 5) ? (SAFETY_LINK_DIAG_FRESH_MS + 1u) : 0u;
    }
    return ESP_OK;
}

static bool g_at_bump_epoch_in_gate = false;
static bool g_at_fake_zone_blocked = false;
static uint8_t g_at_fake_zone_blocked_mask = 0; /* E3o: bit z blocks zone z only (the per-zone gate of the relay phase) */
static uint8_t s_stub_set_blocked_mask = 0;     /* E3o: zones relay_authority_set_zone_blocked(z, true) was called for */
bool relay_authority_zone_blocked(SafetyLinkClass *safety, uint8_t zone_index, uint32_t *out_sources)
{
    (void)safety;
    if (g_at_bump_epoch_in_gate) g_at_fake_off_epoch++; /* LOW-3: an all-off lands during the gate decision */
    const bool mine = zone_index < 8u && ((g_at_fake_zone_blocked_mask >> zone_index) & 1u);
    if (out_sources) *out_sources = mine ? 0x10u : 0u;
    return g_at_fake_zone_blocked || mine;
}

void relay_authority_set_zone_blocked(uint8_t zone_index, bool blocked)
{
    if (blocked && zone_index < 8u) s_stub_set_blocked_mask = (uint8_t)(s_stub_set_blocked_mask | (1u << zone_index));
}

static uint8_t s_stub_zone_latched_mask = 0; /* E3o: bit z = zone z carries a latched guard trip */
bool relay_authority_zone_latched_blocked(uint8_t zone_index)
{
    if (zone_index < 8u && ((s_stub_zone_latched_mask >> zone_index) & 1u)) return true;
    // Always "not latched" -- none of these tests exercise the per-zone
    // latch-clearing path this stub feeds (that is today's separate landed
    // fix); returning false just lets autotune_begin_run_locked() proceed normally.
    (void)zone_index;
    return false;
}

// TODO.md 6A.6 (ownership tags): recorded, not a bare no-op, so the
// STEPPING-loop ownership tests further down can prove autotune_begin_run_locked()
// claims RELAY_OWNER_AUTOTUNE and force_relays_off() (the single release
// chokepoint every terminal path funnels through) releases it -- both
// asserted by call count, not just "did not crash". reset_owner_recorder()
// clears these between tests.
static int s_claim_calls = 0;
static uint8_t s_claim_last_mask = 0;
static relay_owner_t s_claim_last_owner = RELAY_OWNER_NONE;
static int s_release_calls = 0;
static uint8_t s_release_last_mask = 0;

static void reset_owner_recorder(void)
{
    s_claim_calls = 0;
    s_claim_last_mask = 0;
    s_claim_last_owner = RELAY_OWNER_NONE;
    s_release_calls = 0;
    s_release_last_mask = 0;
}

void relay_authority_claim_mask(uint8_t relay_mask, relay_owner_t owner)
{
    s_claim_calls++;
    s_claim_last_mask = relay_mask;
    s_claim_last_owner = owner;
}

void relay_authority_release_mask(uint8_t relay_mask)
{
    s_release_calls++;
    s_release_last_mask = relay_mask;
}

/* The shared heat claim (relay_authority.h) -- autotune_begin_run_locked() now takes
 * this atomically right after state_is_running() confirms a genuine start,
 * on top of (not instead of) the early, non-atomic
 * zones_current_sweep_is_active() check this file already stubs above.
 * Default succeeds so every existing test's real STEPPING-loop path is
 * unchanged; s_test_heat_zone_claim_refused lets
 * test_run_refuses_at_atomic_heat_claim_gate() below prove the LATE gate is
 * independently load-bearing. */
static bool s_test_heat_zone_claim_refused = false;
static int s_heat_zone_claim_begin_calls = 0;
static int s_heat_zone_claim_end_calls = 0;
static relay_heat_zone_claimant_t s_last_heat_zone_claimant = RELAY_HEAT_ZONE_CLAIM_PROFILE;

bool relay_authority_heat_zone_claim_begin(relay_heat_zone_claimant_t who)
{
    s_heat_zone_claim_begin_calls++;
    s_last_heat_zone_claimant = who;
    return !s_test_heat_zone_claim_refused;
}

void relay_authority_heat_zone_claim_end(relay_heat_zone_claimant_t who)
{
    s_heat_zone_claim_end_calls++;
    s_last_heat_zone_claimant = who;
}

/* The NEW per-zone atomic claim (relay_authority.h), added to close the
 * peek-then-commit race found in review of 933a7eec: autotune start peeks
 * profile_executor_zone_is_active() and profile start peeks
 * autotune_engine_is_active_on_zone(), but each peek runs before its own
 * module lock, so two starts on the same zone can both pass. This fake
 * defaults to "always succeeds, no conflict" so every existing test's real
 * STEPPING-loop path is unchanged; s_test_zone_claim_refused lets
 * test_run_refuses_at_atomic_zone_claim_gate() below prove
 * autotune_begin_run_locked() is refused when the EARLY
 * profile_executor_zone_is_active() peek passed but a profile won the
 * atomic claim underneath it -- the exact race window this claim exists to
 * close. */
static bool s_test_zone_claim_refused = false;
static uint8_t s_test_zone_claim_conflict_mask = 0;
static uint8_t s_test_zone_claim_refuse_bits = 0; /* E3o: nonzero = only a claim touching these zones is refused (with s_test_zone_claim_refused) */
static int s_zone_claim_begin_calls = 0;
static int s_zone_claim_end_calls = 0;
static relay_heat_zone_claimant_t s_last_zone_claimant = RELAY_HEAT_ZONE_CLAIM_PROFILE;
static uint8_t s_last_zone_claim_mask = 0;

bool relay_authority_zone_claim_begin(relay_heat_zone_claimant_t who, uint8_t zone_mask,
                                       uint8_t *conflict_mask_out)
{
    s_zone_claim_begin_calls++;
    s_last_zone_claimant = who;
    s_last_zone_claim_mask = zone_mask;
    if (s_test_zone_claim_refused && (s_test_zone_claim_refuse_bits == 0u || (zone_mask & s_test_zone_claim_refuse_bits))) {
        if (conflict_mask_out) {
            *conflict_mask_out = s_test_zone_claim_conflict_mask ? s_test_zone_claim_conflict_mask : zone_mask;
        }
        return false;
    }
    if (conflict_mask_out) {
        *conflict_mask_out = 0;
    }
    return true;
}

void relay_authority_zone_claim_end(relay_heat_zone_claimant_t who, uint8_t zone_mask)
{
    s_zone_claim_end_calls++;
    s_last_zone_claimant = who;
    s_last_zone_claim_mask = zone_mask;
}

// Recorded (not a bare no-op) so the global-fault-source clearing tests
// below can prove BOTH halves of the bug fix: the trip actually asserts the
// source, and starting a new run actually clears it -- not just "did not
// crash". reset_fault_recorder() clears these between tests.
static int s_fault_calls = 0;
static uint32_t s_fault_last_source = 0;
static bool s_fault_last_assert = false;

static void reset_fault_recorder(void)
{
    s_fault_calls = 0;
    s_fault_last_source = 0;
    s_fault_last_assert = false;
}

esp_err_t safety_link_set_fault_source(SafetyLinkClass *link, uint32_t source_mask, bool assert_fault)
{
    (void)link;
    s_fault_calls++;
    s_fault_last_source = source_mask;
    s_fault_last_assert = assert_fault;
    return ESP_OK;
}

/* Spy for the heat-enable (K4) wiring tests below. autotune_engine.c now
 * calls heat_enable_acquire()/heat_enable_release() (heat_enable.h), and
 * heat_enable.c is linked into this executable for real, so the fake goes
 * one layer down: safety_link.c's own request_enable. Its real contract --
 * enable=true refused, and NOTHING sent, on a down link; enable=false always
 * attempted -- is reproduced exactly, because the honest handling of a down
 * link is half of what these tests are for. */
static int  s_req_enable_true_calls = 0;
static int  s_req_enable_false_calls = 0;
static bool s_req_enable_link_up = true;

esp_err_t safety_link_request_enable(SafetyLinkClass *link, bool enable)
{
    (void)link;
    if (enable) {
        s_req_enable_true_calls++;
        return s_req_enable_link_up ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    s_req_enable_false_calls++;
    return ESP_OK;
}

static void reset_heat_enable_recorder(bool link_up)
{
    s_req_enable_link_up = link_up;
    const int depth_before = g_test_stub_lock_depth; /* heat_enable_init() runs a stub take with no matching give: a fixture must not leave that in the process-wide depth */
    heat_enable_init((SafetyLinkClass *)0x1);
    heat_enable_assume_boot_id_seen_for_host_tests();
    g_test_stub_lock_depth = depth_before;
    s_req_enable_true_calls = 0;
    s_req_enable_false_calls = 0;
}

// Recorded the same way, for the relay-cycle-accounting tests below: proves
// autotune's own relay switching reaches relay_cycles.c, not just that the
// call compiles/links. reset_cycles_recorder() clears these between tests.
static int s_cycles_add_calls = 0;
static uint8_t s_cycles_last_mask = 0;
static uint32_t s_cycles_total_added = 0;

static void reset_cycles_recorder(void)
{
    s_cycles_add_calls = 0;
    s_cycles_last_mask = 0;
    s_cycles_total_added = 0;
}

void relay_cycles_add(uint8_t relay_mask, uint32_t cycles)
{
    s_cycles_add_calls++;
    s_cycles_last_mask = relay_mask;
    s_cycles_total_added += cycles;
}

/* E3o: the load cap (0 = unlimited). A test sets it; the relay phase sizes d and the window offsets from it. */
static uint8_t s_stub_max_simultaneous_relays = 0u;
uint8_t zones_config_get_max_simultaneous_relays(void) { return s_stub_max_simultaneous_relays; }

static float s_stub_apply_cal_c; /* every zone's calibration offset as the engine sees it; 0 in every older test */
float zones_config_apply_cal(uint8_t zone_index, float raw_c)
{
    (void)zone_index;
    return raw_c + s_stub_apply_cal_c;
}

bool zones_config_get_guard_thresholds(uint8_t zone_index, float *o1, float *o2, float *o3, float *o4, float *o5,
                                       float *o6, float *o7, float *o8)
{
    (void)zone_index;
    if (o1) *o1 = 0; if (o2) *o2 = 0; if (o3) *o3 = 0; if (o4) *o4 = 0;
    if (o5) *o5 = 0; if (o6) *o6 = 0; if (o7) *o7 = 0; if (o8) *o8 = 0;
    return false;
}

/* v8 overrides. Settable so a test can prove a configured value actually
 * reaches the control path; defaults to "nothing configured", which is what
 * every pre-existing test in this file assumes. */
float g_stub_guard_extra[5] = {0, 0, 0, 0, 0};
bool g_stub_guard_extra_present = false;
float g_stub_exec_thresholds[4] = {0, 0, 0, 0};
bool g_stub_exec_thresholds_present = false;
float g_stub_pc_link_silence_ms = 0.0f;

bool zones_config_get_guard_extra(uint8_t zone_index, float *o1, float *o2, float *o3, float *o4, float *o5)
{
    (void)zone_index;
    if (o1) *o1 = g_stub_guard_extra[0];
    if (o2) *o2 = g_stub_guard_extra[1];
    if (o3) *o3 = g_stub_guard_extra[2];
    if (o4) *o4 = g_stub_guard_extra[3];
    if (o5) *o5 = g_stub_guard_extra[4];
    return g_stub_guard_extra_present;
}

/* ZONES_CFG_VERSION 21->22 (docs/audits/consumer_without_producer_2026-09-06.md
 * finding 1): guard 1's arrival band. Settable, same "a test can prove a
 * configured value actually reaches the control path" reasoning as
 * g_stub_guard_extra above; defaults to 0 (use the firmware default),
 * matching every pre-existing test in this file. */
float g_stub_progress_band_c = 0.0f;
bool zones_config_get_progress_band_c(uint8_t zone_index, float *out_band_c)
{
    (void)zone_index;
    if (out_band_c) *out_band_c = g_stub_progress_band_c;
    return true;
}

/* 2026-09-10 opus review finding B: autotune_engine.c now derives guard 1's
 * climbing-branch window floor from the zone's fitted plant model, via the
 * same zone_model_at() seam profile_executor_feedforward.c/profile_
 * feasibility.c already use (zones_config_accessors.c is not linked into
 * this executable -- see this file's own header comment -- so this needs
 * its own fake, same convention as every other zones_config_get_* stub in
 * this file). Settable per-zone (indexed by zone), defaulting to "no model"
 * (returns false, all-zero outs) so every pre-existing test in this file
 * that never touches this feature sees exactly today's "don't touch
 * window_s" behaviour -- identical to test_profile_executor_prestart.c's
 * own g_stub_model_valid/zones_config_get_model() default. */
static bool g_stub_model_valid[MAX31856_CHANNEL_COUNT] = {false};
static float g_stub_model_k_dc[MAX31856_CHANNEL_COUNT] = {0};
static float g_stub_model_tau_s[MAX31856_CHANNEL_COUNT] = {0};
static float g_stub_model_dead_time_s[MAX31856_CHANNEL_COUNT] = {0};
#ifndef AT_HOST_STUBS_OWN_ZONE_MODEL /* sim_at_m1 links sim_firing_eval.c, which defines zone_model_at and zones_config_get_coupling */
bool zone_model_at(uint8_t zone_index, float T_c, float *out_k_dc, float *out_tau_s, float *out_dead_time_s)
{
    (void)T_c;
    if (zone_index >= MAX31856_CHANNEL_COUNT) return false;
    if (out_k_dc) *out_k_dc = g_stub_model_k_dc[zone_index];
    if (out_tau_s) *out_tau_s = g_stub_model_tau_s[zone_index];
    if (out_dead_time_s) *out_dead_time_s = g_stub_model_dead_time_s[zone_index];
    return g_stub_model_valid[zone_index];
}
#endif

bool zones_config_get_executor_thresholds(uint8_t zone_index, float *o1, float *o2, float *o3, float *o4)
{
    (void)zone_index;
    if (o1) *o1 = g_stub_exec_thresholds[0];
    if (o2) *o2 = g_stub_exec_thresholds[1];
    if (o3) *o3 = g_stub_exec_thresholds[2];
    if (o4) *o4 = g_stub_exec_thresholds[3];
    return g_stub_exec_thresholds_present;
}

bool zones_config_get_pc_link_abort_silence_ms(float *out_ms)
{
    if (out_ms) *out_ms = g_stub_pc_link_silence_ms;
    return true;
}

static float s_stub_heater_window_ms = 0.0f, s_stub_heater_min_on_ms = 0.0f, s_stub_heater_min_off_ms = 0.0f; /* 0 = engine default */
bool zones_config_get_heater_cfg(uint8_t zone_index, float *out_window_ms, float *out_min_on_ms, float *out_min_off_ms)
{
    (void)zone_index;
    if (out_window_ms) *out_window_ms = s_stub_heater_window_ms;
    if (out_min_on_ms) *out_min_on_ms = s_stub_heater_min_on_ms;
    if (out_min_off_ms) *out_min_off_ms = s_stub_heater_min_off_ms;
    return false;
}

// ATWIN M4: guard 8 limit per zone (0 = off, every older test) and the zone names the start refusal prints.
static float s_stub_cross_zone_delta_c[3];
static const char *s_stub_zone_name[3] = {"", "", ""};
bool zones_config_get_cross_zone_delta(uint8_t zone_index, float *out_max_delta_c)
{
    const float v = (zone_index < 3u) ? s_stub_cross_zone_delta_c[zone_index] : 0.0f;
    if (out_max_delta_c) *out_max_delta_c = v;
    return v > 0.0f;
}
bool zones_config_get_name(uint8_t zone_index, char *out, size_t out_cap)
{
    if (!out || out_cap == 0u || zone_index >= 3u) return false;
    snprintf(out, out_cap, "%s", s_stub_zone_name[zone_index]);
    return true;
}

// E3f: per-zone masks for the all-zones tuned-set tests; default 0x01 everywhere as before.
static uint8_t s_stub_relay_mask_z[3] = {0x01, 0x01, 0x01};
static bool s_stub_relay_mask_fail = false;
bool zones_config_get_relay_mask(uint8_t zone_index, uint8_t *out_mask)
{
    // A nonzero mask so autotune_begin_run_locked() (real code, called for real by
    // the STEPPING-loop tests below) doesn't refuse the run with "zone has
    // no relay mask configured" -- unreached by the prestart tests (see
    // this file's header comment), so not a behavior change for them.
    if (out_mask) *out_mask = (zone_index < 3u) ? s_stub_relay_mask_z[zone_index] : 0x01;
    return !s_stub_relay_mask_fail;
}

bool zones_config_get_sanity_rate(uint8_t zone_index, float *out_c_per_min)
{
    (void)zone_index;
    if (out_c_per_min) *out_c_per_min = 0.0f;
    return false;
}

// Configurable per-test (default 0.0f, i.e. this stub's original hardcoded
// behavior) via set_stub_max_temp_c() below -- see that function's comment
// for why this needed to change from an unconditional 0.0f.
static float s_stub_max_temp_c = 0.0f;

// Configurable per-test (default 0.0f, same convention as s_stub_max_temp_c
// above -- direct assignment, no setter). Added for the relay setpoint
// window tests, which need a real min_temp_c on both sides of the guard
// window fix, not just the hardcoded 0.0f every earlier test relied on.
static float s_stub_min_temp_c = 0.0f;

static float s_stub_max_temp_z[3] = {-1.0f, -1.0f, -1.0f}; // E3f: per-zone max_temp_c, negative = use the scalar
bool zones_config_get_temp_limits(uint8_t zone_index, float *out_max_temp_c, float *out_min_temp_c)
{
    if (out_max_temp_c) *out_max_temp_c = (zone_index < 3u && s_stub_max_temp_z[zone_index] >= 0.0f) ? s_stub_max_temp_z[zone_index] : s_stub_max_temp_c;
    if (out_min_temp_c) *out_min_temp_c = s_stub_min_temp_c;
    return false;
}

// Configurable per-test (default 0, this stub's original hardcoded
// behavior) via direct assignment, same convention as s_stub_max_temp_c
// above -- test_finalize_fit_persists_valid_cross_gain_cells() below needs
// a real thermo_count so autotune_finalize_fit()'s cross-zone loop does not refuse
// every peer cell with "j >= thermo_count" before ever reaching the new
// persist step.
static uint8_t s_stub_thermo_count = 0;

uint8_t zones_config_get_thermo_count(void)
{
    return s_stub_thermo_count;
}

/* 2026-08-30 (ZONES_CFG_VERSION 10->11): autotune_finalize_fit()'s new persist step
 * (see autotune_engine.c's own comment) needs this symbol to link.
 * Records every call (zone_index, neighbor_index, coeff) rather than just
 * refusing, so test_finalize_fit_persists_valid_cross_gain_cells() below can
 * observe exactly what autotune_finalize_fit() tried to persist -- succeeds
 * unconditionally by default, same "default succeeds" convention this
 * file's header comment documents for the STEPPING-loop's other setters. */
typedef struct {
    bool called;
    float coeff;
    /* ZONES_CFG_VERSION 11->12 (DATA PLUMBING pass): the setter widened to
     * also carry tau_s/dead_time_s -- recorded here the same unconditional
     * way coeff is, so a test can observe exactly what autotune_finalize_fit() tried
     * to persist for all three, not just the gain. */
    float tau_s;
    float dead_time_s;
} coupling_cell_call_t;
static coupling_cell_call_t s_coupling_cell_calls[MAX31856_CHANNEL_COUNT][MAX31856_CHANNEL_COUNT];

static void reset_coupling_cell_calls(void)
{
    memset(s_coupling_cell_calls, 0, sizeof(s_coupling_cell_calls));
}

/* 2026-08-31 defect fix: mirrors the real setter's bound (zones_http.c's
 * zones_config_set_coupling_cell(): finite, 0..ZONE_COUPLING_COEFF_MAX,
 * nonzero diagonal refused). Previously this fake accepted ANY value
 * unconditionally, which meant autotune_engine.c's OWN isfinite/range guard
 * (autotune_finalize_fit(), ~line 437 -- the guard that decides whether to call this
 * setter AT ALL) had no negative test: stubbing that guard to `if (0)`
 * still passed 156/156, because the fake could not tell "the guard skipped
 * the call" from "the call happened and the fake let a bad value through
 * anyway". `called` is still recorded unconditionally (even for a rejected
 * value) so a test can distinguish those two cases: a working guard never
 * calls this at all for an out-of-range gain (called stays false); a broken
 * guard calls it and gets refused (called becomes true, return value
 * false) -- either way the real bound is enforced here exactly like the
 * production setter, so a test built on this fake proves something real. */
/* 2026-08-31 panic fix: autotune_finalize_fit()'s persist step now hands its
 * coupling_persist_job_t to uart_bridge_ext_run_on_flash_worker() instead of
 * calling zones_config_set_coupling_cell() directly (see autotune_engine.c's
 * own comment for the coredump this fixes). This host build has no separate
 * flash-worker task to hand a job to -- it runs fn(arg) synchronously,
 * in-line, which is externally indistinguishable to every test above and
 * below: they only ever observe s_coupling_cell_calls[][], not which task
 * made the call. Recording the call count separately (not reusing an
 * existing counter) lets a future test assert the persist step went through
 * this path at all, not just that the cells landed. */
int g_flash_worker_submit_calls = 0;
/* Flash-worker lock-inversion audit 2026-10-09 F2: the real worker runs
 * UART autotune handlers (status, abort, accept, start) that take s_at.lock.
 * This stub plays that worker: if any lock is held at dispatch time (the
 * stub semaphore's process-wide g_test_stub_lock_depth -- the only lock these
 * paths hold is s_at.lock), the worker would block on it while the caller
 * blocks on the worker. That deadlock is recorded and the job is NOT run,
 * the same as on the board, where it never completes. */
int g_flash_worker_dispatch_under_lock = 0;
esp_err_t uart_bridge_ext_run_on_flash_worker(void (*fn)(void *arg), void *arg)
{
    g_flash_worker_submit_calls++;
    if (!fn) {
        return ESP_ERR_INVALID_ARG;
    }
    if (g_test_stub_lock_depth > 0) {
        g_flash_worker_dispatch_under_lock++;
        return ESP_ERR_TIMEOUT;
    }
    fn(arg);
    return ESP_OK;
}

/* Total of every zones_config_set_* stub call, so a refused accept can be
 * proven to have written NOTHING (not just set_pid/set_max_ramp). */
static int s_zones_write_total = 0;
bool zones_config_set_coupling_cell(uint8_t zone_index, uint8_t neighbor_index, float coeff, float tau_s,
                                     float dead_time_s)
{
    s_zones_write_total++;
    if (zone_index >= MAX31856_CHANNEL_COUNT || neighbor_index >= MAX31856_CHANNEL_COUNT) {
        return false;
    }
    s_coupling_cell_calls[zone_index][neighbor_index].called = true;
    s_coupling_cell_calls[zone_index][neighbor_index].coeff = coeff;
    s_coupling_cell_calls[zone_index][neighbor_index].tau_s = tau_s;
    s_coupling_cell_calls[zone_index][neighbor_index].dead_time_s = dead_time_s;
    if (zone_index == neighbor_index) {
        return coeff == 0.0f && tau_s == 0.0f && dead_time_s == 0.0f;
    }
    if (!isfinite(coeff) || coeff < 0.0f || coeff > ZONE_COUPLING_COEFF_MAX) {
        return false;
    }
    /* ZONES_CFG_VERSION 11->12: same all-or-nothing bound the real setter
     * enforces -- see zones_config_set_coupling_cell()'s own header comment. */
    return isfinite(tau_s) && tau_s >= 0.0f && tau_s <= ZONE_MODEL_TIME_MAX_S && isfinite(dead_time_s) &&
           dead_time_s >= 0.0f && dead_time_s <= ZONE_MODEL_TIME_MAX_S;
}

/* ZONES_CFG_VERSION 11->12 stub siblings of zones_config_get_coupling() just
 * below -- same "tests set it directly before calling autotune_finalize_fit()" role,
 * for coupling_tau_s[]/coupling_dead_time_s[]. Unused by the (C)
 * ceiling-reachability check (that one only ever needed the gain), but
 * autotune_finalize_fit() itself does not call these getters -- kept purely so this
 * translation unit still provides every symbol autotune_engine.c/zones_http.h
 * declare, same reason zones_config_get_coupling() exists here at all. */
static float s_stub_coupling_tau_row[MAX31856_CHANNEL_COUNT][MAX31856_CHANNEL_COUNT];
static float s_stub_coupling_dead_time_row[MAX31856_CHANNEL_COUNT][MAX31856_CHANNEL_COUNT];

bool zones_config_get_coupling_tau(uint8_t zone_index, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (zone_index >= MAX31856_CHANNEL_COUNT || !out_row) {
        return false;
    }
    memcpy(out_row, s_stub_coupling_tau_row[zone_index], sizeof(s_stub_coupling_tau_row[zone_index]));
    return true;
}

bool zones_config_get_coupling_dead_time(uint8_t zone_index, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (zone_index >= MAX31856_CHANNEL_COUNT || !out_row) {
        return false;
    }
    memcpy(out_row, s_stub_coupling_dead_time_row[zone_index], sizeof(s_stub_coupling_dead_time_row[zone_index]));
    return true;
}

/* 2026-08-31 defect fix: autotune_finalize_fit()'s (C) ceiling-reachability check now
 * folds in this zone's already-measured cross-coupling from every other
 * zone (zones_config_get_coupling(), zones_http.h ~line 158's "row i is the
 * AFFECTED zone" convention) rather than asking whether the zone can reach
 * its own ceiling completely alone. Backed by its own storage, separate
 * from s_coupling_cell_calls[][] above (that one only records what
 * autotune_finalize_fit() itself WROTE this run, via the single-cell setter; this one
 * is what a PRIOR run already measured and autotune_finalize_fit() now READS back) --
 * tests set it directly via s_stub_coupling_row[][] before calling
 * autotune_finalize_fit(). Defaults to all-zero, i.e. "nothing measured yet", the
 * same convention zones_http.c's real getter documents for an unmeasured
 * cell -- which is exactly the "no coupling data" degrade case the new (C)
 * check has to handle safely (see its own comment in autotune_engine.c). */
static float s_stub_coupling_row[MAX31856_CHANNEL_COUNT][MAX31856_CHANNEL_COUNT];

static void reset_stub_coupling_row(void)
{
    memset(s_stub_coupling_row, 0, sizeof(s_stub_coupling_row));
}

#ifndef AT_HOST_STUBS_OWN_ZONE_MODEL
bool zones_config_get_coupling(uint8_t zone_index, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (zone_index >= MAX31856_CHANNEL_COUNT || !out_row) {
        return false;
    }
    memcpy(out_row, s_stub_coupling_row[zone_index], sizeof(s_stub_coupling_row[zone_index]));
    return true;
}
#endif

// Configurable per-test (default 0x01, i.e. this stub's original hardcoded
// behavior -- zone 0 -> channel 0, matching MAX31856_read_all()'s stub above
// and every STEPPING-loop test below). test_run_refuses_zone_with_no_
// thermo_mask() sets this to 0 to exercise the new prestart refusal in
// autotune_begin_run_locked(); every other test leaves it at the default and
// is unaffected.
static uint8_t s_stub_thermo_mask = 0x01;
/* A6 out-of-order peers: nonzero entry [z] overrides peer zone z's mask (0 keeps the identity mapping). */
static uint8_t s_stub_peer_mask[MAX31856_CHANNEL_COUNT];

/* A5: the zone's configured thermocouple sheath tau (0 = no tube): the relay phase tracks the lead through it for guard 5. */
static float s_stub_tc_sheath_tau_s[MAX31856_CHANNEL_COUNT];
bool zones_config_get_tc_sheath_tau(uint8_t zone_index, float *out_tau_s)
{
    if (zone_index >= MAX31856_CHANNEL_COUNT || !out_tau_s) return false;
    *out_tau_s = s_stub_tc_sheath_tau_s[zone_index];
    return true;
}
bool zones_config_set_tc_sheath_tau(uint8_t zone_index, float tau_s)
{
    if (zone_index >= MAX31856_CHANNEL_COUNT || !(tau_s >= 0.0f)) return false;
    s_stub_tc_sheath_tau_s[zone_index] = tau_s;
    return true;
}

/* WIZSIZE: the entered kiln size and the zones' own power (the first-heat estimate reads them); no measured normal current. */
static float s_stub_coil_power_w[MAX31856_CHANNEL_COUNT];
static uint16_t s_stub_kiln_volume_dl = 0;
bool zones_config_get_coil_power_w(uint8_t zone_index, float *out_power_w)
{
    if (zone_index >= MAX31856_CHANNEL_COUNT || !out_power_w) return false;
    *out_power_w = s_stub_coil_power_w[zone_index];
    return true;
}
bool zones_config_set_coil_power_w_no_save(uint8_t zone_index, float power_w)
{
    if (zone_index >= MAX31856_CHANNEL_COUNT) return false;
    s_stub_coil_power_w[zone_index] = power_w;
    return true;
}
uint16_t zones_config_get_kiln_volume_dl(void) { return s_stub_kiln_volume_dl; }
bool zones_config_set_kiln_volume_dl_no_save(uint16_t dl)
{
    s_stub_kiln_volume_dl = dl;
    return true;
}
static float s_az_normal_a[MAX31856_CHANNEL_COUNT]; /* programmable: stored measured current, 0 = not measured */
bool zones_config_get_normal_current(uint8_t zone_index, float *out_amps, bool *out_measured)
{
    if (zone_index >= MAX31856_CHANNEL_COUNT || !out_amps || !out_measured) return false;
    *out_amps = s_az_normal_a[zone_index];
    *out_measured = s_az_normal_a[zone_index] > 0.0f;
    return true;
}

bool zones_config_get_thermo_mask(uint8_t zone_index, uint8_t *out_mask)
{
    /* The configurable mask is the zone under test (zone 0). A6: the engine now reads every PEER
     * through its own mask too, so a peer zone gets the identity mapping (zone i -> channel i). */
    if (out_mask) {
        *out_mask = (zone_index == 0) ? s_stub_thermo_mask : (uint8_t)(1u << zone_index);
        if (zone_index != 0 && zone_index < MAX31856_CHANNEL_COUNT && s_stub_peer_mask[zone_index] != 0) {
            *out_mask = s_stub_peer_mask[zone_index];
        }
    }
    return true;
}

// docs/ON_OFF_ZONE.md step 1: same shape as s_stub_thermo_mask above --
// false (HEATER) by default so every existing test in this file is
// unaffected; test_run_refuses_on_off_zone() below sets this true to
// exercise autotune_begin_run_locked()'s new prestart refusal.
static bool s_stub_zone_is_on_off = false;

static bool s_stub_zone_on_off_z[3]; // E3f: per-zone, or-ed with the scalar
bool zone_is_on_off(uint8_t zone_index)
{
    return s_stub_zone_is_on_off || (zone_index < 3u && s_stub_zone_on_off_z[zone_index]);
}

// SPARE_RELAY_ONOFF_PLAN.md sec 10: monitor-only predicate stand-in, false by default.
static bool s_stub_zone_monitor_only = false;

static bool s_stub_zone_monitor_only_z[3]; // E3f: per-zone, or-ed with the scalar
bool zone_is_monitor_only(uint8_t zone_index)
{
    return s_stub_zone_monitor_only || (zone_index < 3u && s_stub_zone_monitor_only_z[zone_index]);
}

static bool s_stub_live_conflict = false;
bool zones_config_get_live_conflict(char *buf, size_t cap)
{
    if (!s_stub_live_conflict) {
        return false;
    }
    snprintf(buf, cap, "K3/J8 is assigned to zone 1 and zone 2");
    return true;
}

static bool s_stub_zones_valid = true; /* B-H1: false = the zones config is not loaded yet (the boot restore must wait and keep the record) */
bool zones_config_is_valid(void)
{
    // True so autotune_begin_run_locked() (real code, called for real by the
    // STEPPING-loop tests below) doesn't refuse the run with "zone config
    // failed to load" -- unreached by the prestart tests (see this file's
    // header comment), so not a behavior change for them.
    return s_stub_zones_valid;
}

// B2 (opus review, 2026-08-27): autotune_begin_run_locked() now refuses to start
// while a zone current sweep is active -- see zones_current_sweep_is_active()'s
// doc comment (zones_http.h). Settable so test_run_refuses_while_zone_sweep_
// is_active() below can exercise the real refusal; default false so the real
// STEPPING-loop tests elsewhere in this file, which call autotune_begin_run_locked()
// for real, are unaffected.
static bool s_test_sweep_active = false;
bool zones_current_sweep_is_active(void)
{
    return s_test_sweep_active;
}

/* Configurable (default false, matching this stub's original hardcoded
 * "never persists" behavior) so a test exercising the former one-zone accept's
 * tuning-quality write can flip it to true -- same convention as
 * s_stub_set_pid_result below. */
static bool s_stub_set_model_result = false;
static int s_stub_set_model_call_count = 0;
static bool s_stub_atomic_reject = false; /* F1: combined model+gains setter refuses */
static float s_stub_set_model_last_k = 0.0f, s_stub_set_model_last_tau = 0.0f, s_stub_set_model_last_dead = 0.0f;
bool zones_config_set_model(uint8_t zone_index, float k_dc, float tau_s, float dead_time_s)
{
    s_stub_set_model_call_count++;
    s_zones_write_total++;
    s_stub_set_model_last_k = k_dc;
    s_stub_set_model_last_tau = tau_s;
    s_stub_set_model_last_dead = dead_time_s;
    (void)zone_index;
    return s_stub_set_model_result;
}

/* docs/audits/high_temperature_transfer_analysis_2026-09-08.md item 1:
 * the former one-zone accept's accept path now calls this right after
 * zones_config_set_model() succeeds, with the fit's measured baseline/
 * ambient. Default true (this run's real behavior for existing tests never
 * asserting on it) plus call-count/last-args capture, same convention as
 * s_stub_set_coupling_diag_k_dc_* below. */
static bool s_stub_set_model_fit_context_result = true;
static int s_stub_set_model_fit_context_call_count = 0;
static uint8_t s_stub_set_model_fit_context_zone = 0xFF;
static float s_stub_set_model_fit_context_temp_c = 0.0f;
static float s_stub_set_model_fit_context_ambient_c = 0.0f;
bool zones_config_set_model_fit_context(uint8_t zone_index, float fit_temp_c, float fit_ambient_c)
{
    s_zones_write_total++;
    s_stub_set_model_fit_context_call_count++;
    s_stub_set_model_fit_context_zone = zone_index;
    s_stub_set_model_fit_context_temp_c = fit_temp_c;
    s_stub_set_model_fit_context_ambient_c = fit_ambient_c;
    return s_stub_set_model_fit_context_result;
}

/* docs/audits/adaptive_tune_vs_owner_requirements_2026-09-11.md item 4:
 * the former one-zone accept's accept path now ALSO calls this right after
 * zones_config_set_model() succeeds, re-anchoring adaptive_tune_model.c's
 * ratchet-prevention baseline to the fresh model this autotune just wrote --
 * same "configurable result + call-count/last-args capture" convention as
 * s_stub_set_model_fit_context_* just above, so a test can prove both the
 * positive (called, with the exact same gain as model_k_dc) and the
 * negative (NOT called when the model persist fails or on the RELAY path,
 * which never calls zones_config_set_model() at all). */
static bool s_stub_set_autotune_baseline_k_dc_result = true;
static int s_stub_set_autotune_baseline_k_dc_call_count = 0;
static uint8_t s_stub_set_autotune_baseline_k_dc_zone = 0xFF;
static float s_stub_set_autotune_baseline_k_dc_value = 0.0f;
bool zones_config_get_autotune_baseline_k_dc(uint8_t zone_index, float *out_k_dc)
{
    (void)zone_index;
    if (out_k_dc) *out_k_dc = 0.0f;
    return true;
}
bool zones_config_set_autotune_baseline_k_dc(uint8_t zone_index, float k_dc)
{
    s_zones_write_total++;
    s_stub_set_autotune_baseline_k_dc_call_count++;
    s_stub_set_autotune_baseline_k_dc_zone = zone_index;
    s_stub_set_autotune_baseline_k_dc_value = k_dc;
    return s_stub_set_autotune_baseline_k_dc_result;
}

/* PID_EXPANSION_PLAN.md section 3.2 follow-up: the former one-zone accept's
 * on-board coupling_diag_k_dc identification pass writes this alongside
 * zones_config_set_model() above, from the SAME fitted gain. Configurable
 * result (default true, so the STEPPING-loop tests that reach a real
 * accept() elsewhere in this file are unaffected) plus call-count/last-args
 * capture, same convention as s_stub_set_model_result and
 * s_stub_tuning_quality_* just above/below -- lets a test prove both the
 * positive (written, with the exact same gain as model_k_dc) and the
 * negative (NOT called when model persist fails or on the RELAY path). */
static bool s_stub_set_coupling_diag_k_dc_result = true;
static int s_stub_set_coupling_diag_k_dc_call_count = 0;
static uint8_t s_stub_set_coupling_diag_k_dc_zone = 0xFF;
static float s_stub_set_coupling_diag_k_dc_value = 0.0f;
bool zones_config_set_coupling_diag_k_dc(uint8_t zone_index, float k_dc)
{
    s_zones_write_total++;
    s_stub_set_coupling_diag_k_dc_call_count++;
    s_stub_set_coupling_diag_k_dc_zone = zone_index;
    s_stub_set_coupling_diag_k_dc_value = k_dc;
    return s_stub_set_coupling_diag_k_dc_result;
}

/* ZONES_CFG_VERSION 12->13 -- captures the LAST call's arguments (zone_index
 * and *q) so a test can assert the former one-zone accept's STEP-success path
 * wrote exactly the fields the fit produced, without this file needing its
 * own copy of zones_cfg_t/NVS machinery. s_stub_tuning_quality_call_count
 * lets a test also prove the negative -- that this is NOT called when the
 * model failed to persist, or on the RELAY path, or before accept() reaches
 * the write at all. */
static uint8_t s_stub_tuning_quality_zone = 0xFF;
static zone_tuning_quality_t s_stub_tuning_quality_written;
static int s_stub_tuning_quality_call_count = 0;
static bool s_stub_set_tuning_quality_result = true;
bool zones_config_set_tuning_quality(uint8_t zone_index, const zone_tuning_quality_t *q)
{
    s_zones_write_total++;
    s_stub_tuning_quality_zone = zone_index;
    if (q) {
        s_stub_tuning_quality_written = *q;
    }
    s_stub_tuning_quality_call_count++;
    return s_stub_set_tuning_quality_result;
}

/* Configurable (default false, this stub's original hardcoded behavior --
 * same convention as s_stub_max_temp_c/s_test_sweep_active above) so
 * test_autotune_engine_accept_gates_on_settled() below can exercise
 * the former one-zone accept's real success path, not just its early refusals
 * (every other test in this file only reaches the "before start" or
 * "no DONE result" refusals, which never call this stub at all). */
static bool s_stub_set_pid_result = false;
/* Proves accept() holds its own zone reservation across this exact write: when armed, this stub records
 * whether s_at.external_write_reserved is set at the moment accept() writes the gains. Disarmed by default. */
static bool s_probe_flag_during_set_pid = false;
static bool s_probe_flag_seen = false;
/* Fake zone gain store + call count: a stand-in for "what zones config now
 * holds", so a refused accept() can be proven to have written nothing. */
static float s_fake_zone_kp = 0.0f, s_fake_zone_ki = 0.0f, s_fake_zone_kd = 0.0f;
static float s_fake_zone_max_ramp = 0.0f;
static int s_fake_set_pid_call_count = 0;
bool zones_config_set_pid(uint8_t zone_index, float kp, float ki, float kd)
{
    s_zones_write_total++;
    s_fake_set_pid_call_count++;
    if (s_stub_set_pid_result) {
        s_fake_zone_kp = kp; s_fake_zone_ki = ki; s_fake_zone_kd = kd;
    }
    if (s_probe_flag_during_set_pid) {
        s_probe_flag_seen = s_at.external_write_reserved;
    }
    return s_stub_set_pid_result;
}

/* Dev review 9 L2: accept() now goes through the _checked setter so it can tell a run-claimed
 * refusal from a bad value. s_stub_set_pid_busy makes the stub report BUSY_RUNNING without
 * touching the fake store, modelling the real setter's claim re-check inside zones_cfg_lock. */
static bool s_stub_set_pid_busy = false;
zones_set_result_t zones_config_set_pid_checked(uint8_t zone_index, float kp, float ki, float kd)
{
    if (s_stub_set_pid_busy) {
        s_zones_write_total++;
        s_fake_set_pid_call_count++;
        return ZONES_SET_BUSY_RUNNING;
    }
    return zones_config_set_pid(zone_index, kp, ki, kd) ? ZONES_SET_OK : ZONES_SET_REJECTED;
}

/* Dev review 9 L1: stand-in for adaptive_tune_any_write_in_flight(); a test sets it to model the
 * run-end apply pass holding write_in_flight. Never set outside the test that wants it. */
static bool s_stub_adaptive_write_in_flight = false;
bool adaptive_tune_any_write_in_flight(void)
{
    return s_stub_adaptive_write_in_flight;
}

/* TODO.md 6A.4 -- the former one-zone accept's opt-in ceiling-adopt write.
 * Call-count/last-args capture, same convention as
 * s_stub_set_coupling_diag_k_dc_* above, so a test can prove both the
 * positive (called with exactly the run's predicted_max_ramp_c_per_hr, only
 * when adopt_ceiling was passed) and the negative (NOT called when
 * adopt_ceiling is false/omitted -- the default -- or when the predicted
 * ceiling is <=0, or on the RELAY path, or when the model itself failed to
 * persist). Default true so a positive-path test does not also have to set
 * this. */
static bool s_stub_set_max_ramp_result = true;
static bool s_stub_set_max_ramp_ram_on_fail = false;
static float s_stub_get_max_ramp_value; /* fwd: defined with the getter stub below */
static int s_stub_set_max_ramp_call_count = 0;
static uint8_t s_stub_set_max_ramp_zone = 0xFF;
static float s_stub_set_max_ramp_value = -1.0f;
bool zones_config_set_max_ramp(uint8_t zone_index, float c_per_hr)
{
    s_zones_write_total++;
    s_stub_set_max_ramp_call_count++;
    s_stub_set_max_ramp_zone = zone_index;
    s_stub_set_max_ramp_value = c_per_hr;
    if (s_stub_set_max_ramp_result) {
        s_fake_zone_max_ramp = c_per_hr;
    }
    if (!s_stub_set_max_ramp_result && s_stub_set_max_ramp_ram_on_fail) {
        s_stub_get_max_ramp_value = c_per_hr; /* nvs_save() failed AFTER the RAM write */
    }
    return s_stub_set_max_ramp_result;
}

/* Companion getter for the "never silently tighten" check in autotune_
 * engine_accept()'s ceiling-adoption path: the stored ceiling it reads
 * back before deciding ADOPTED vs SKIPPED_WOULD_TIGHTEN. Default 0.0f/true
 * ("no ceiling configured yet") so every pre-existing adopt-ceiling test
 * above, written before this getter existed, keeps adopting exactly as
 * before -- a test that wants the tighten-skip path sets
 * s_stub_get_max_ramp_value/s_stub_get_max_ramp_result explicitly. */
static bool s_stub_get_max_ramp_result = true;
static float s_stub_max_ramp_z[3] = {-1.0f, -1.0f, -1.0f}; // E3f: per-zone, negative = use the scalar
static float s_stub_get_max_ramp_value = 0.0f;
bool zones_config_get_max_ramp(uint8_t zone_index, float *out_c_per_hr)
{
    if (out_c_per_hr) {
        *out_c_per_hr = (zone_index < 3u && s_stub_max_ramp_z[zone_index] >= 0.0f) ? s_stub_max_ramp_z[zone_index] : s_stub_get_max_ramp_value;
    }
    return s_stub_get_max_ramp_result;
}
// ---------------------------------------------------------------------------
// THE READINESS FIRING INTERLOCK, extended to autotune (owner decision
// 2026-09-09, same day as App/drivers/safety/readiness_gate.h's original
// firing-only gate). autotune_begin_run_locked() -- the single choke point
// every autotune start path funnels through (autotune_engine_run(),
// autotune_engine_run_to_target(), autotune_engine_run_relay()) -- now calls
// readiness_gate_refuses_start() before anything else it does, so this file
// -- which #includes autotune_engine.c directly -- must supply a body for the
// one symbol that gate declares rather than defines. Everything that DECIDES
// anything is static inline in readiness_gate.h and runs FOR REAL here: these
// tests drive the actual interlock, not a stand-in for it.
// test_readiness_gate.c proves the DECISION over all 64 fact combinations;
// these tests prove the WIRING at this second call site.
//
// DEFAULT IS FULLY READY (not zeroed), same reasoning as
// test_profile_executor_prestart.c's identical fake: a zeroed
// readiness_gate_facts_t is a board with an unverified E-stop and a down
// safety link, which the real gate refuses -- every pre-existing test in this
// file that expects autotune_begin_run_locked() to get past its early guards
// (starting with test_run_refuses_before_start() just above) would have
// started failing for a reason that has nothing to do with what it is
// testing.
static readiness_gate_facts_t s_test_readiness_facts = {
    .recovery_mode = false,
    .safety_link_up = true,
    .safety_trip_mask = 0u,
    .crash_have_record = false,
    .crash_acknowledged = false,
    .estop_verified = true,
};
void readiness_gate_collect(readiness_gate_facts_t *out)
{
    if (out != NULL) {
        *out = s_test_readiness_facts;
    }
}
static void reset_readiness_facts_to_ready(void)
{
    s_test_readiness_facts.recovery_mode = false;
    s_test_readiness_facts.safety_link_up = true;
    s_test_readiness_facts.safety_trip_mask = 0u;
    s_test_readiness_facts.crash_have_record = false;
    s_test_readiness_facts.crash_acknowledged = false;
    s_test_readiness_facts.estop_verified = true;
}

// backup_import_restore_in_flight() fake -- same reasoning as
// test_profile_executor_prestart.c's identical fake (2026-09-28, A4 review
// follow-up A): backup_import.c is not linked into this executable.
static bool s_test_restore_in_flight = false;
bool backup_import_restore_in_flight(void)
{
    return s_test_restore_in_flight;
}

// HTTP audit E1 finding 1: see test_profile_executor_prestart.c's identical fake.
static uint32_t s_test_zones_gen = 0;
static bool s_test_zones_gen_step = false; /* E6b: every read moves the generation on, so any later comparison sees "the zones changed" */
uint32_t zones_config_generation(void)
{
    const uint32_t g = s_test_zones_gen;
    if (s_test_zones_gen_step) s_test_zones_gen++;
    return g;
}
static bool s_test_zones_gen_bump_after_heat_claim = false;
bool zones_config_changed_since(uint32_t gen_snapshot)
{
    if (gen_snapshot != s_test_zones_gen) return true;
    return s_test_zones_gen_bump_after_heat_claim && s_heat_zone_claim_begin_calls > 0;
}

// LCD review R1/R2: danger_mode_blocks_start() fake -- closed, open from the start (early gate), or
// opening only after the heat claim is published (commit recheck).
static bool s_test_danger_mode_active = false;
static bool s_test_danger_opens_after_heat_claim = false;
bool danger_mode_blocks_start(void)
{
    return s_test_danger_mode_active || (s_test_danger_opens_after_heat_claim && s_heat_zone_claim_begin_calls > 0);
}

// Factory reset in flight: see test_profile_executor_prestart.c's identical fake.
static bool s_test_reset_in_flight = false;
bool relay_authority_reset_in_flight(void)
{
    return s_test_reset_in_flight;
}

/* Dev review 9 fix review (F1/F3/F5): stand-ins for the atomic model+PID setter and the idle-only
 * coupling-cell setter. Composed from this file's existing fakes so their hooks/probes still fire. */
static bool s_stub_claim_busy = false; /* models the real setter's in-lock heat-claim re-check */
zones_set_result_t zones_config_set_model_and_pid_checked(uint8_t zone_index, float k_dc, float tau_s,
                                                          float dead_time_s, float kp, float ki, float kd,
                                                          const float *expect_prior_pid, uint8_t model_source)
{
    if (zone_index < 8) s_c1_model_source[zone_index] = model_source;
    if (s_stub_claim_busy || s_stub_set_pid_busy) {
        return ZONES_SET_BUSY_RUNNING;
    }
    if (s_stub_atomic_reject) {
        return ZONES_SET_REJECTED;
    }
    (void)expect_prior_pid; /* Accept passes NULL */
    (void)zones_config_set_model(zone_index, k_dc, tau_s, dead_time_s); /* records the call/args */
    return zones_config_set_pid(zone_index, kp, ki, kd) ? ZONES_SET_OK : ZONES_SET_REJECTED;
}
bool zones_config_set_coupling_cell_if_idle(uint8_t zone_index, uint8_t neighbor_index, float coeff, float tau_s,
                                            float dead_time_s)
{
    if (s_stub_claim_busy) {
        return false;
    }
    return zones_config_set_coupling_cell(zone_index, neighbor_index, coeff, tau_s, dead_time_s);
}

// E3f: control mode per zone for the all-zones tuned set (default PID).
static zone_control_mode_t s_stub_ctrl_mode_z[3] = {ZONE_CONTROL_MODE_PID, ZONE_CONTROL_MODE_PID, ZONE_CONTROL_MODE_PID};
bool zones_config_get_control_mode(uint8_t zone_index, zone_control_mode_t *out_mode)
{
    if (zone_index >= 3u) return false;
    if (out_mode) *out_mode = s_stub_ctrl_mode_z[zone_index];
    return true;
}

// E3k: the seams autotune_engine_allzones.c reaches (S8 limit cache, schedule feasibility), moved here from the prestart
// test so every includer of the engine files links. Programmable: the s_az_* statics.
static bool  s_az_s8_set = false;
static float s_az_s8_c_per_min = 0.0f;
/* First-heat power sources (wizsize): the Pico nameplate power (0x0319) and mains voltage (0x030E); 0 = never set. */
static float s_az_nameplate_w = 0.0f;
static float s_az_mains_v = 0.0f;
size_t safety_cfg_store_param_count(void) { return 4u; }
bool safety_cfg_store_get_by_index(size_t index, safety_cfg_param_t *out)
{
    if (index >= 4u || out == NULL) return false;
    memset(out, 0, sizeof(*out));
    static const uint16_t ids[4] = {0x0100, 0x0204, 0x0319, 0x030E};
    out->param_id = ids[index];
    out->set = (index == 0u) ? true : (index == 1u) ? s_az_s8_set : (index == 2u) ? (s_az_nameplate_w > 0.0f) : (s_az_mains_v > 0.0f);
    out->value.f32_val = (index == 0u) ? 1.0f : (index == 1u) ? s_az_s8_c_per_min : (index == 2u) ? s_az_nameplate_w : s_az_mains_v;
    return true;
}
static uint8_t s_az_feas_zone = 0xFFu;
static profile_seg_verdict_t s_az_feas_verdict = PROFILE_SEG_OK;
static float s_az_feas_target_c = -1.0f; /* >= 0: the verdict is returned only for a segment with this target (degrees C), otherwise OK */
static uint8_t s_az_feas_zone_b = 0xFFu; /* a second failing zone, same rules */
static profile_seg_verdict_t s_az_feas_verdict_b = PROFILE_SEG_OK;
static float s_az_feas_target_b_c = -1.0f;
static uint8_t s_az_feas_zone_c = 0xFFu; /* a third failing zone, same rules */
static profile_seg_verdict_t s_az_feas_verdict_c = PROFILE_SEG_OK;
static float s_az_feas_target_c_c = -1.0f;
static unsigned s_az_feas_calls = 0u;
profile_seg_verdict_t profile_feasibility_segment_in_mask(uint8_t zone_index, uint8_t zone_mask, float start_c,
                                                          const profile_segment_t *seg)
{
    (void)zone_mask; (void)start_c;
    s_az_feas_calls++;
    if (zone_index == s_az_feas_zone && (s_az_feas_target_c < 0.0f || fabsf(seg->target_c - s_az_feas_target_c) < 0.01f)) return s_az_feas_verdict;
    if (zone_index == s_az_feas_zone_b && (s_az_feas_target_b_c < 0.0f || fabsf(seg->target_c - s_az_feas_target_b_c) < 0.01f)) return s_az_feas_verdict_b;
    if (zone_index == s_az_feas_zone_c && (s_az_feas_target_c_c < 0.0f || fabsf(seg->target_c - s_az_feas_target_c_c) < 0.01f)) return s_az_feas_verdict_c;
    return PROFILE_SEG_OK;
}
const char *profile_feasibility_verdict_str(profile_seg_verdict_t v)
{
    return v == PROFILE_SEG_TOO_FAST ? "too_fast" : v == PROFILE_SEG_UNREACHABLE ? "unreachable" : "ok";
}


#endif

// Persisted all-zones DONE result (persist/autotune_az_persist.h): an in-memory store so the engine tests see every write, read and erase.
// The store's own file I/O is tested for real by test_autotune_az_persist.c.
static az_persist_rec_t s_azp_file;
static bool s_azp_have = false;
static int s_azp_writes = 0, s_azp_erases = 0;
static bool s_azp_fail_write = false;
static bool s_azp_retry = false;     /* the read could not be completed (no memory / I/O error): read says RETRY */
static bool s_azp_bad_size = false;  /* the file is present but of another size: read says BAD */
static uint32_t s_azp_gen = 0u;      /* the store's erase generation (bumped by every erase / kiln reset) */
static unsigned s_azp_reads = 0u;
static void (*s_azp_after_write_fn)(void) = NULL;
uint32_t autotune_az_persist_gen(void)
{
    return s_azp_gen;
}
bool autotune_az_persist_write(const az_persist_rec_t *r, uint32_t gen)
{
    s_azp_writes++;
    if (s_azp_fail_write || r == NULL) return false;
    if (gen == s_azp_gen) { /* a write queued behind an erase is dropped by the real store */
        s_azp_file = *r;
        s_azp_have = true;
    }
    if (s_azp_after_write_fn) {
        void (*fn)(void) = s_azp_after_write_fn;
        s_azp_after_write_fn = NULL;
        fn();
    }
    return true;
}
azp_read_t autotune_az_persist_read(az_persist_rec_t *out)
{
    s_azp_reads++;
    if (!s_azp_have || out == NULL) return AZP_READ_ABSENT;
    if (s_azp_retry) return AZP_READ_RETRY;
    if (s_azp_bad_size) return AZP_READ_BAD;
    *out = s_azp_file;
    return AZP_READ_OK;
}
bool autotune_az_persist_erase(void)
{
    s_azp_erases++;
    s_azp_gen++;
    s_azp_have = false;
    return true;
}
esp_err_t autotune_az_persist_erase_for_reset(void)
{
    (void)autotune_az_persist_erase();
    return ESP_OK;
}

// B-M2: the kiln config and per-zone tc type / cal offset / gains the engine hashes at DONE and compares on restore and Accept.
static int32_t s_stub_cfg_id = 7;
static bool s_stub_swap_pending = false;
static int s_stub_swap_asks = 0;
static uint8_t s_stub_tc_type_z[3] = {5, 5, 5};
static float s_stub_cal_offset_z[3] = {0.0f, 0.0f, 0.0f};
static float s_stub_pid_z[3][3] = {{1.0f, 0.01f, 0.0f}, {1.0f, 0.01f, 0.0f}, {1.0f, 0.01f, 0.0f}};
int32_t kiln_cfg_store_get_active_id(void)
{
    return s_stub_cfg_id;
}
bool kiln_cfg_swap_is_pending(void)
{
    s_stub_swap_asks++;
    return s_stub_swap_pending;
}
bool zones_config_get_tc_type(uint8_t zone_index, uint8_t *out_tc_type)
{
    if (zone_index >= 3u || !out_tc_type) return false;
    *out_tc_type = s_stub_tc_type_z[zone_index];
    return true;
}
bool zones_config_get_cal_offset(uint8_t zone_index, float *out_cal_offset_c)
{
    if (zone_index >= 3u || !out_cal_offset_c) return false;
    *out_cal_offset_c = s_stub_cal_offset_z[zone_index];
    return true;
}
bool zones_config_get_pid(uint8_t zone_index, float *out_kp, float *out_ki, float *out_kd)
{
    if (zone_index >= 3u) return false;
    if (out_kp) *out_kp = s_stub_pid_z[zone_index][0];
    if (out_ki) *out_ki = s_stub_pid_z[zone_index][1];
    if (out_kd) *out_kd = s_stub_pid_z[zone_index][2];
    return true;
}
