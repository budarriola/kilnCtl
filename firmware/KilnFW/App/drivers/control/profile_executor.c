#include "zones_thermo_mask.h"
#include "../common/unit_text.h" /* AUDIT5 LOW-1: UT_ABS / UT_DELTA unit-carrying temperatures */
#include "kiln/read_order.h"
#include "esp_attr.h" /* EXT_RAM_BSS_ATTR (RAM-04, 2026-10-16: task-only data, no ISR/DMA/cache-off access) */
#include "profile_executor.h"
#include "profile_executor_internal.h"
#include "executor_approach_cap.h" /* RULEHDR: the executor rules shared with the tests: approach-rate cap, ramp-lock decision, ramp stepping */
#include "executor_ramp_lock.h"
#include "executor_ramp_step.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h> /* free() -- reload_live_profile_if_changed()'s candidate blob is heap-allocated, see profile_executor_firing_stats.c's established pattern */
#include <string.h>

#include <time.h>

#include "esp_heap_caps.h" /* heap_caps_malloc() */
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "adaptive_tune.h" /* PID_EXPANSION_PLAN.md Phase 7d -- see that file's own header comment */
#include "autotune_engine.h"
#include "firing_trace.h" /* FD-02: durable per-firing trace, RAM-only append from here */
#include "heat_enable.h"
#include "heater_output.h"
#include "kiln_io_owner.h"
#include "live_profile.h" /* live_profile_generation()/live_profile_load_working() -- pass 1 pickup poll */
#include "ota_state.h" /* ota_http_heat_blocked_by_update() -- heat_interlock.h's own doc comment */
#include "profile_executor_live_pickup.h"
#include "profile_executor_at_boot_pi.h" /* E3i */
#include "profiles_validate.h" /* profiles_validate_candidate(), profile_validate_mode_t */
#include "pid.h"
#include "pid_fuzzy.h"
#include "ramp_assist_cfg.h"
#include "tc_lag_comp.h"
#include "relay_authority.h"
#include "relay_cycles.h"
#include "run_state.h"
#include "dualwrite_window.h" /* FILESYSTEM.md dual-write window: note a completed firing
                                * that ran with cfg_fs live, toward the "one complete firing run
                                * file-backed" exit criterion -- see the two call sites below */
#include "cfg_fs.h" /* cfg_fs_is_available() -- gates the note above on the filesystem
                      * actually having been the live path for this run */
#include "safety_trip_words.h" /* safety_fault_source_words() -- ROADMAP.md M13, decode the
                                 * fault-source mask for the operator instead of a bare hex value */
#include "sim_backend.h"
#include "stack_margin.h" /* stack_margin_register() -- Opus review round 3, item 5: a real
                           * uxTaskGetStackHighWaterMark() reading for this task and its watchdog,
                           * readable over the link's GET_STACK_MARGIN (uart_bridge.c) without a
                           * debugger, before this fix's ~250-300B estimated peak stack addition
                           * (solve_hold_for_zone()/gauss_solve_partial_pivot()) is trusted on
                           * hardware. */
#include "thermo_channel_read.h"
#include "tc_reading_hold.h"
#include "thermo_combine.h"
#include "zone_coupling_solve.h"
#include "zones_config_accessors.h"
#include "ct_topology.h"
#include "safety_cfg_store.h" /* g3lag: guard 3 CT evidence reads committed i_present_a / k_ct */

const char *PE_TAG = "profile_executor";

/* Guard 9: control-tick liveness (TODO.md 6A.3/6A.7). A second, independent
 * task -- "a control loop cannot be its own watchdog" -- checks that the
 * control task's last-tick timestamp keeps moving and force-drops relays if
 * it doesn't. */
#define WATCHDOG_CHECK_PERIOD_MS 2000u
#define WATCHDOG_TICK_DEAD_MS 10000u

/* Packed history storage (see profile_executor.h's note on
 * profile_history_entry_t and history_slot_t's own doc comment in profile_
 * executor_internal.h for the current per-slot byte count and the 2026-09-01
 * move to PSRAM).
 *
 * Resolution, and why each is enough for a *trend line over a firing*:
 *   elapsed  units of HISTORY_SAMPLE_PERIOD_S (30 s), u16 -> 22 days
 *   temps    0.1 degC, i16 -> +/-3276.7 degC, well past any thermocouple's
 *            range; HISTORY_TEMP_INVALID encodes NaN
 *   duty     whole percent, u8; 255 encodes "no value"
 * The graph this feeds is a multi-hour trend, not a scope trace. */
EXT_RAM_BSS_ATTR s_exec_state_t s_exec;
EXT_RAM_BSS_ATTR runk_list_t s_runk; /* COOLING M1, see profile_executor_internal.h */

_Static_assert(TC_LAG_COMP_TAU_MAX_S == (unsigned)ZONE_TC_SHEATH_TAU_MAX_S &&
                   TC_LAG_COMP_TAU_MIN_S == (unsigned)ZONE_TC_SHEATH_TAU_MIN_S,
               "zone tc_sheath_tau_s bounds must match tc_lag_comp.h");

/* ROADMAP.md M15 "Mode-state sprawl" -- see profile_executor_internal.h's
 * big table comment for the full rule list and rationale; this is just the
 * mechanical check against it. Called once per control tick (below, near
 * the end of the locked section) and by host tests directly. Pure: reads
 * s_exec, writes nothing, does no I/O of
 * its own beyond the ESP_LOGE/assert() on a violation. */
uint32_t exec_mode_state_check(char *out_first_violation, size_t out_cap)
{
    uint32_t violations = 0;
    char first[160] = {0};

#define EXEC_MODE_VIOLATION(fmt, ...)                                                            \
    do {                                                                                          \
        violations++;                                                                             \
        char _msg[160];                                                                           \
        snprintf(_msg, sizeof(_msg), fmt, ##__VA_ARGS__);                                          \
        ESP_LOGE(PE_TAG, "exec_mode_state_check: %s", _msg);                                       \
        if (first[0] == '\0') {                                                                   \
            memcpy(first, _msg, sizeof(first));                                                    \
        }                                                                                          \
    } while (0)

    /* Rule 4: no active zone while IDLE. */
    if (s_exec.state == PROFILE_EXEC_IDLE) {
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (s_exec.zones[zi].active) {
                EXEC_MODE_VIOLATION("rule 4: zone %u active while state==IDLE", (unsigned)zi + 1u);
            }
        }
    }

    /* Rule 5: dwelling only while RUNNING/PAUSED. */
    if (s_exec.dwelling && s_exec.state != PROFILE_EXEC_RUNNING && s_exec.state != PROFILE_EXEC_PAUSED) {
        EXEC_MODE_VIOLATION("rule 5: dwelling==true while state=%d (not RUNNING/PAUSED)", (int)s_exec.state);
    }

    /* Rules 1 and 6 (autotune driving a zone a profile run also has; the one-zone relay's setpoint) are gone with the one-zone autotunes: the
     * all-zones autotune is an executor run itself, so a second owner of a zone cannot arise. */

    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        zone_runtime_t *z = &s_exec.zones[zi];

        /* Rule 2: cooling_limited is a PID/PID_FUZZY-only diagnostic. */
        if (z->cooling_limited && z->control_mode != ZONE_CONTROL_MODE_PID &&
            z->control_mode != ZONE_CONTROL_MODE_PID_FUZZY) {
            EXEC_MODE_VIOLATION("rule 2: zone %u cooling_limited==true but control_mode=%d (not PID/PID_FUZZY)",
                                (unsigned)zi + 1u, (int)z->control_mode);
        }

        /* Rule 3: a faulted zone's relay must never read commanded on. */
        if (z->faulted && z->relay_commanded_on) {
            EXEC_MODE_VIOLATION("rule 3: zone %u faulted==true but relay_commanded_on==true", (unsigned)zi + 1u);
        }
    }

#undef EXEC_MODE_VIOLATION

    if (out_first_violation != NULL && out_cap > 0) {
        strncpy(out_first_violation, first, out_cap - 1);
        out_first_violation[out_cap - 1] = '\0';
    }
    return violations;
}

/* docs/audits/profile_executor_panic_2026-09-24.md, owner decision 2026-09-24:
 * see exec_mode_state_check()'s doc comment above for the full "why" --
 * the assert() at this module's real control-loop call site used to reboot
 * the board in production the one time it fired live (a global thermal
 * guard tripping mid-dwell). On ESP_PLATFORM that call site calls this
 * instead. Latched via s_exec.mode_state_fault_latched (cleared at the next
 * profile_executor_run()) so a violation that persists tick to tick forces
 * FAULTED/heaters-off/log exactly once per run, not every tick -- a control
 * loop that force-drops relays and ESP_LOGE's every 100ms forever is its own
 * kind of harm. mode_state_violation_count is a lifetime-of-this-boot
 * diagnostics counter (never reset), reported over GET /api/profile_exec,
 * so this class of violation is visible without grepping the device log
 * ring (which drops lines silently under volume). Returns true only on the
 * call that newly forced FAULTED, so the caller can record the run-state
 * breadcrumb exactly as it does for a guard trip (run_faulted_this_tick).
 * Must be called with s_exec.lock held. */
bool exec_handle_mode_state_violation(uint32_t mode_violations, const char *first_violation)
{
    if (mode_violations == 0) {
        return false;
    }
    s_exec.mode_state_violation_count++;
    if (s_exec.mode_state_fault_latched) {
        /* Already forced FAULTED for this run -- don't re-log or re-force
         * relays off every tick. */
        return false;
    }
    s_exec.mode_state_fault_latched = true;
    ESP_LOGE(PE_TAG,
             "exec_mode_state_check found %lu violation(s) -- forcing FAULTED, heaters off, run continues "
             "(no reboot): %s",
             (unsigned long)mode_violations, first_violation != NULL ? first_violation : "?");
    /* An already-FAULTED run (a guard trip earlier this tick) keeps its own
     * fault_reason/fault_guard -- that is the cause the operator needs; the
     * violation itself is still logged above and counted. */
    bool was_faulted = (s_exec.state == PROFILE_EXEC_FAULTED);
    exec_enter_terminal_state(PROFILE_EXEC_FAULTED);
    if (!was_faulted) {
        strncpy(s_exec.fault_reason, first_violation != NULL ? first_violation : "exec_mode_state_check violation",
                sizeof(s_exec.fault_reason) - 1);
        s_exec.fault_reason[sizeof(s_exec.fault_reason) - 1] = '\0';
        s_exec.fault_zone = -1;
        s_exec.fault_guard = THERMAL_GUARD_TRIP_NONE; /* not a thermal_guard_trip_t fault -- see fault_guard's own doc */
    }
    /* Abnormal stop -- same relay teardown escalate_guard_trip()'s GLOBAL
     * branch and the watchdog's forced FAULTED transition use: force every
     * active zone's relay off, force every relay/IO segment off without
     * honoring leave_on_at_end (io_segs_tick() only runs while RUNNING, so
     * nothing else would ever finish a segment once this run is FAULTED),
     * then release this run's relay claim, heat claim and K4 request so a
     * relay this run touched is not left refused to /api/relay, the LCD, or
     * the UART bridge as "owned by a running profile" -- see
     * release_profile_relay_claim()'s own doc comment. */
    force_all_relays_off();
    io_segs_force_all_off(false);
    release_profile_relay_claim();

    return true;
}

/* g3lag 2026-12-19: guard 3 CT evidence for zone zi. True only when this zone has a calibrated, unshared
 * CT and the safety link's current data is fresh; then *cur_a is the zone's CT current and *thr_a the weld
 * threshold. The threshold deliberately ignores the stored normal_current_a (it goes stale when an element is
 * replaced): max(committed i_present_a, GUARD3_CT_MIN_ABS_A). Per-channel summed topology and CTs shared with
 * another zone are refused (a neighbour's current would read as a weld). */
#define GUARD3_CT_MIN_ABS_A WELD_FLOOR_A /* WELD-REPORT: the stuck-on relay check reads the same absolute floor (profile_executor_weld.h) */
#define GUARD3_CT_MAX_AGE_MS 3000u
#define GUARD3_VETO_EXPIRE_S 30.0f /* MED-1: relay-on time without on-current after which the CT plausibility latch is dropped */
#if defined(__GNUC__)
#define GUARD3_NOINLINE __attribute__((noinline))
#else
#define GUARD3_NOINLINE
#endif
/* H2/L6: one safety-link status read and one committed-param scan per executor tick (guard3_ct_refresh). The
 * status read is a stack local of that noinline function (freed on return, so the executor task entry's frame
 * never carries a safety_link_status_t); only the params and the three currents are kept in this BSS struct.
 * guard3_ct_probe_snap() is then a tiny per-zone lookup. s_g3: executor task only; s_g3_at: engine task only. */
typedef struct {
    bool installed;     /* ct_installed set AND nonzero: unset reads as NO evidence here (H9 keeps its own default) */
    bool summed;
    bool link_ok;       /* the status read succeeded */
    bool link_fresh;    /* up, has data, age <= GUARD3_CT_MAX_AGE_MS */
    bool estop;         /* SAFETY_FLAG_ESTOP in the last status read (advice text only) */
    float i_present;
    float k_ct[3];
    float current_a[3];
} g3snap_t;
/* s_g3: the executor task's snapshot; s_g3_at: the autotune engine task's own (atrelayct: the engine reads the same evidence on its own task, so
 * the two never share a half-written snapshot). Both are filled by the one guard3_snap_refresh(). */
static g3snap_t s_g3;
static EXT_RAM_BSS_ATTR g3snap_t s_g3_at; /* engine task only (task context, no ISR/cache-off access: PSRAM like s_exec) */
typedef enum { G3CT_NONE = 0, G3CT_STALE, G3CT_OK } g3ct_t;
static GUARD3_NOINLINE void guard3_snap_refresh(g3snap_t *g)
{
    memset(g, 0, sizeof(*g));
    size_t n = safety_cfg_store_param_count();
    uint8_t topo_map[3] = { 0u, 1u, 2u }, topo_mask = 0u, topo_val = 0u;
    bool topo_set = false;
    for (size_t i = 0; i < n; i++) {
        safety_cfg_param_t row;
        memset(&row, 0, sizeof(row));
        if (!safety_cfg_store_get_by_index(i, &row) || !row.set) continue;
        if (row.param_id == 0x0109) g->installed = row.value.u8_val != 0u;
        else if (row.param_id == 0x0301) g->i_present = row.value.f32_val;
        else if (row.param_id >= 0x0308 && row.param_id <= 0x030A) g->k_ct[row.param_id - 0x0308] = row.value.f32_val;
        else if (row.param_id == CT_TOPOLOGY_PARAM_ID) { topo_set = true; topo_val = row.value.u8_val; }
        else if (row.param_id >= CT_TOPOLOGY_ZONE_CH_BASE && row.param_id < CT_TOPOLOGY_ZONE_CH_BASE + 3u) {
            topo_map[row.param_id - CT_TOPOLOGY_ZONE_CH_BASE] = row.value.u8_val;
            topo_mask |= (uint8_t)(1u << (row.param_id - CT_TOPOLOGY_ZONE_CH_BASE));
        }
    }
    if (!g->installed || !s_exec.safety) return;
    g->summed = ct_topology_derive_summed(topo_map, topo_mask, topo_set, topo_val); /* same scan as ct_topology_committed_summed() */
    safety_link_status_t st;
    memset(&st, 0, sizeof(st));
    if (safety_link_get_status(s_exec.safety, &st) != ESP_OK) return;
    g->link_ok = true;
    g->estop = (st.flags & SAFETY_FLAG_ESTOP) != 0u;
    /* SAFETY_LINK_AGE_NEVER is far above GUARD3_CT_MAX_AGE_MS, so the age limit already rejects "no frame yet" */
    g->link_fresh = st.link_up && st.age_ms <= GUARD3_CT_MAX_AGE_MS;
    for (int c = 0; c < 3; c++) g->current_a[c] = st.current_a[c];
}
static GUARD3_NOINLINE void guard3_ct_refresh(void)
{
    guard3_snap_refresh(&s_g3);
}
/* Per-zone CT evidence for guard 3 (g3lag): G3CT_OK when the zone has a calibrated, unshared CT and fresh link
 * data (then *cur_a is the zone's CT current and *thr_a the weld threshold); G3CT_STALE when it would, but the link
 * data is not fresh; G3CT_NONE otherwise. The threshold ignores the stored normal_current_a (it goes stale when
 * an element is replaced): max(committed i_present_a, GUARD3_CT_MIN_ABS_A). Summed topology and CTs shared with
 * another zone are refused (a neighbour's current would read as a weld). */
static GUARD3_NOINLINE g3ct_t guard3_ct_probe_snap(const g3snap_t *g, uint8_t zi, float *cur_a, float *thr_a)
{
    uint8_t mask = 0;
    if (!g->installed || g->summed || !zones_config_get_ct_mask(zi, &mask) || (mask & 0x7u) == 0) {
        return G3CT_NONE;
    }
    mask &= 0x7u;
    for (uint8_t zj = 0; zj < MAX31856_CHANNEL_COUNT; zj++) {
        uint8_t m2 = 0;
        if (zj != zi && zones_config_get_ct_mask(zj, &m2) && (m2 & mask)) return G3CT_NONE;
    }
    for (uint8_t c = 0; c < 3; c++) {
        if ((mask & (1u << c)) && !(g->k_ct[c] > 0.0f)) return G3CT_NONE; /* uncalibrated */
    }
    if (!g->link_ok || !g->link_fresh) return G3CT_STALE;
    float sum = 0.0f;
    for (uint8_t c = 0; c < 3; c++) {
        if (!(mask & (1u << c))) continue;
        if (!isfinite(g->current_a[c])) return G3CT_STALE; /* bad sample: neither counts nor resets */
        sum += g->current_a[c];
    }
    *cur_a = sum;
    *thr_a = (g->i_present > GUARD3_CT_MIN_ABS_A) ? g->i_present : GUARD3_CT_MIN_ABS_A;
    return G3CT_OK;
}
/* M2: this zone's full-power rise rate at its CURRENT temperature, 60 x max(K - (T - Tamb), floor) / tau
 * (K = steady-state rise above ambient at duty 1). 0 = no model. */
static float guard3_full_power_rate(const zone_runtime_t *z, float temp_c, float ambient_c)
{
    if (!(z->ff_enabled && z->ff_tau_s > 0.0f && z->ff_k_dc > 0.0f)) return 0.0f;
    float head = z->ff_k_dc - (temp_c - ambient_c);
    float floor_c = 0.05f * z->ff_k_dc;
    if (!(head > floor_c)) head = floor_c;
    return 60.0f * head / z->ff_tau_s;
}
/* M4: the response time guard 3 scales its rate settle from: the larger of this run's measured first response
 * and the identified dead time (the latter alone is the hot value, the tube's cold lag is several times longer). */
static float guard3_response_time(const zone_runtime_t *z, uint8_t zi)
{
    float r = 0.0f;
    if (s_exec.at_bp[zi].enabled && isfinite(s_exec.at_bp[zi].bp.resp.l_meas_s) && s_exec.at_bp[zi].bp.resp.l_meas_s > r) {
        r = s_exec.at_bp[zi].bp.resp.l_meas_s;
    }
    if (z->ff_enabled && isfinite(z->ff_dead_time_s) && z->ff_dead_time_s > r) r = z->ff_dead_time_s;
    return r;
}
/* ctnormdrift: advice that a zone's stored normal_current_a no longer matches what its own CT measures (an element was replaced).
 * Fed from guard3_fill_input() with the same per-zone CT evidence guard 3 uses (ok = guard3_ct_probe() said G3CT_OK: installed, unshared,
 * calibrated, fresh link). Counts only while the relay is commanded on, skips the first CTN_SETTLE_S of each on-stretch (the sensor envelope
 * rises in about 1 s), and every CTN_WINDOW_S of qualifying on-time compares the mean on-current with the stored normal: set above
 * CTN_SET_FRAC, clear within CTN_CLEAR_FRAC (hysteresis). Never gates a start, trips or writes the stored value. Executor task only. */
#define CTN_SETTLE_S 2.0f
#define CTN_WINDOW_S 60.0f
#define CTN_SET_FRAC 0.25f
#define CTN_CLEAR_FRAC 0.20f
static GUARD3_NOINLINE void ctn_drift_tick(uint8_t zi, bool ok, float cur_a, bool relay_on, float dt_s)
/* relay_on is z->relay_commanded_on: the state apply_relay() actually settled on the PREVIOUS tick (the fill runs before this tick's
 * apply_relay), which is the interval a CT sample taken now covers. The heater decision (heater_state.relay_on) would also count time
 * an authority block kept the relay open, and the sample would then read about 0 A. */
{
    if (!relay_on || !isfinite(dt_s) || dt_s <= 0.0f) {
        if (!relay_on) s_exec.ctn_stretch_s[zi] = 0.0f;
        return;
    }
    const float age = s_exec.ctn_stretch_s[zi];
    s_exec.ctn_stretch_s[zi] = age + dt_s;
    if (!ok || age < CTN_SETTLE_S) return;
    s_exec.ctn_on_s[zi] += dt_s;
    s_exec.ctn_as[zi] += cur_a * dt_s;
    if (s_exec.ctn_on_s[zi] < CTN_WINDOW_S) return;
    const float mean = s_exec.ctn_as[zi] / s_exec.ctn_on_s[zi];
    s_exec.ctn_on_s[zi] = 0.0f;
    s_exec.ctn_as[zi] = 0.0f;
    float norm = 0.0f;
    bool measured = false;
    const uint8_t bit = (uint8_t)(1u << zi);
    if (!zones_config_get_normal_current(zi, &norm, &measured) || !measured || !(norm > 0.0f)) {
        CTN_MASK_CLEAR(bit);
        s_exec.ctn_mean_a[zi] = 0.0f;
        return;
    }
    const float dev = fabsf(mean - norm) / norm;
    if (dev > CTN_SET_FRAC) {
        CTN_MASK_SET(bit);
        s_exec.ctn_mean_a[zi] = mean;
    } else if (dev <= CTN_CLEAR_FRAC) {
        CTN_MASK_CLEAR(bit);
        s_exec.ctn_mean_a[zi] = 0.0f;
    } else if (s_exec.ctn_mask & bit) {
        s_exec.ctn_mean_a[zi] = mean; /* held: show the latest measurement */
    }
}

/* atrelayct: the CT half of guard 3's input, shared by every caller that judges a relay it drives itself: this executor tick (s_g3), the all-zones
 * autotune relay phase and the single-zone autotune engine (profile_executor_at_g3_evidence(), s_g3_at). Probe, per-run latch (g3_on_a / g3_noi_s),
 * current-drift advice (ctn_*) and the five gin->ct_* fields, with the one set of constants above. relay_on is the heater decision, relay_cmd the
 * state the relay actually settled on the previous tick (ctn_drift_tick's note). Per-zone state lives in s_exec, see profile_executor_at_g3_evidence(). */
#define EXEC_CTS_SET_S 300.0f /* SENSOR-SILENT: relay-on seconds without a usable sample before the notice */
/* SENSOR-SILENT (docs/sim/G4FOLLOW_STUDY.md 12.6): a zone with a configured current sensor (a measured normal current is stored: only its presence is read, never its value) whose relay is on and that
 * delivers no usable sample for EXEC_CTS_SET_S relay-on seconds while the safety link is up gets the ct_silent bit. A lost link has its own notice, so those seconds do not count (and do not reset). Any usable
 * sample clears the count and the bit. A sensor shared by zones or summed for the whole kiln is no evidence for one zone (`ok` is false for good there), but it is not silent: its finite reading counts as a
 * sample here. A zone with no sensor assigned is never judged. A notice only: no fault, no gating (nothing reads cts_mask but the status). */
static GUARD3_NOINLINE bool cts_reading_alive(const g3snap_t *g, uint8_t zi)
{
    uint8_t mask = 0;
    if (!zones_config_get_ct_mask(zi, &mask) || (mask & 0x7u) == 0) return !g->summed || isfinite(g->current_a[2]); /* no sensor of its own: nothing to be silent, except the one summed sensor */
    mask &= 0x7u;
    bool shared = g->summed;
    for (uint8_t zj = 0; zj < MAX31856_CHANNEL_COUNT && !shared; zj++) {
        uint8_t m2 = 0;
        shared = zj != zi && zones_config_get_ct_mask(zj, &m2) && (m2 & mask) != 0u;
    }
    if (!shared) return false; /* its own sensor: only a usable sample (ok) counts */
    for (uint8_t c = 0; c < 3; c++) {
        if ((mask & (1u << c)) && !isfinite(g->current_a[c])) return false;
    }
    return true;
}
static GUARD3_NOINLINE void cts_tick(const g3snap_t *g, uint8_t zi, bool ok, bool relay_on, float dt_s)
{
    const uint8_t bit = (uint8_t)(1u << zi);
    const bool link = g->link_ok && g->link_fresh;
    if (ok || (link && cts_reading_alive(g, zi))) {
        s_exec.cts_s[zi] = 0.0f;
        if (s_exec.cts_mask & bit) EXEC_MASK_CLEAR(cts_mask, bit);
        return;
    }
    if (!relay_on || !link || !isfinite(dt_s) || dt_s <= 0.0f) return;
    float norm = 0.0f;
    bool measured = false;
    if (!(zones_config_get_normal_current(zi, &norm, &measured) && measured && norm > 0.0f)) return;
    s_exec.cts_s[zi] += dt_s;
    if (s_exec.cts_s[zi] >= EXEC_CTS_SET_S) EXEC_MASK_SET(cts_mask, bit);
}
static GUARD3_NOINLINE void guard3_ct_apply(const g3snap_t *g, thermal_guard_input_t *gin, uint8_t zi, bool relay_on, bool relay_cmd, float dt_s)
{
    float cur_a = 0.0f, thr_a = 0.0f;
    g3ct_t ct = guard3_ct_probe_snap(g, zi, &cur_a, &thr_a);
    bool ok = (ct == G3CT_OK);
    cts_tick(g, zi, ok, relay_on, dt_s);
    /* M1: remember the highest CT reading seen with this zone's relay on during THIS run. */
    if (ok && relay_on && cur_a > s_exec.g3_on_a[zi]) s_exec.g3_on_a[zi] = cur_a;
    /* MED-1: the latch must not outlive a failed sensor. Relay-on time with a fresh link and the current below the
     * threshold accumulates ACROSS pulses (production time-proportioning is a 60 s window with a 10 s minimum on,
     * so low-duty on-stretches are shorter than the expiry; a consecutive-stretch rule would never fire there).
     * Current at or above the threshold while on resets the accumulation; stale and relay-off ticks neither count
     * nor reset. At GUARD3_VETO_EXPIRE_S the latch is cleared and re-latches the normal way. */
    if (ok && relay_on && isfinite(dt_s) && dt_s > 0.0f) {
        if (cur_a >= thr_a) {
            s_exec.g3_noi_s[zi] = 0.0f;
        } else {
            s_exec.g3_noi_s[zi] += dt_s;
            if (s_exec.g3_noi_s[zi] >= GUARD3_VETO_EXPIRE_S) {
                s_exec.g3_on_a[zi] = 0.0f;
                s_exec.g3_noi_s[zi] = 0.0f;
            }
        }
    }
    /* g4ct (third review MED-2): did the sensor read on-current during this zone's most recent relay-on stretch? A stretch starts on the first relay-on tick after an off tick
     * and clears the bit (whether or not the sensor is usable then); current at or above the threshold with the relay on sets it; relay-off ticks leave it alone. Guard 4 reads it
     * (ct_live_stretch) for the two-window grace above the band. Not the 30 s ct_veto latch: that one is dropped for a dead element and is not "last stretch" evidence either. */
    {
        const uint8_t gbit = (uint8_t)(1u << zi);
        if (ok) EXEC_MASK_SET(g4_sample_mask, gbit); /* G4CLIMB: a usable sample arrived at least once this run (a dead element reads 0 A here; a kiln without a sensor never gets here) */
        if (relay_on) {
            if (!(s_exec.g4_prevon_mask & gbit)) EXEC_MASK_CLEAR(g4_stretch_mask, gbit);
            if (ok && cur_a >= GUARD3_CT_MIN_ABS_A) { EXEC_MASK_SET(g4_stretch_mask, gbit); EXEC_MASK_SET(g4_seen_mask, gbit); } /* guard 4's evidence: the absolute floor, never i_present (the Pico sets it from half the smallest stored normal) */
            if (ok) { /* onezone1a: relay-on seconds since the sensor last read on-current (the finish-short end needs current measured recently, not just in a past stretch) */
                if (cur_a >= GUARD3_CT_MIN_ABS_A) s_exec.g4_oncur_age_s[zi] = 0.0f;
                else if (isfinite(dt_s) && dt_s > 0.0f && s_exec.g4_oncur_age_s[zi] < EXEC_G4_ONCUR_NONE) s_exec.g4_oncur_age_s[zi] += dt_s;
            }
            EXEC_MASK_SET(g4_prevon_mask, gbit);
        } else {
            EXEC_MASK_CLEAR(g4_prevon_mask, gbit);
        }
    }
    ctn_drift_tick(zi, ok, cur_a, relay_cmd, dt_s);
    g4f_win_tick(zi, ok && relay_on, cur_a, dt_s); /* g4follow rule E: the 120 s relay-on current window */
    gin->ct_live_stretch = ok && (s_exec.g4_stretch_mask & (uint8_t)(1u << zi)) != 0u;
    gin->ct_live_run = ok && (s_exec.g4_seen_mask & (uint8_t)(1u << zi)) != 0u; /* g4ct HIGH-1: run-level proof (on-current seen with the relay on this run), not the 30 s ct_veto latch; own bit, the G12 notice state is never a guard input */
    gin->ct_evidence = ok;
    gin->ct_stale = (ct == G3CT_STALE);
    gin->ct_veto = ok && s_exec.g3_on_a[zi] >= thr_a; /* plausible only if the CT has shown on-current >= threshold */
    gin->ct_current_a = cur_a;
    gin->ct_weld_threshold_a = thr_a;
    gin->ct_g4_threshold_a = GUARD3_CT_MIN_ABS_A; /* guard 4 reads current against the absolute floor only: no decision may use a stored normal (or the Pico's i_present, half the smallest stored normal) as a ratio */
}

/* G12 "relay is on but no current flows" notice (owner/coordinator 2026-12-20). ADVICE ONLY: it never trips, never gates a start and is never an input
 * to any guard (guards 1/2/7, the Pico, ...): a CT showing current does not prove the thermocouple sees the heat, and a CT showing none does not
 * prove the zone is not heating, so the thermal guards keep their own evidence. Per zone with a usable per-zone CT (ct_evidence: calibrated, unshared,
 * fresh link and CT sample). A usable second: the relay has been commanded on for at least NOCUR_ON_RUN_S in a row and K4 has been known closed
 * for at least NOCUR_K4_S. Plausible only if current at/above the threshold was seen earlier this run OR the zone has a measured stored normal current above 0
 * (an element dead from the start; the stored value only says a calibrated sensor exists, it is never compared as a ratio). NOCUR_SET_S usable seconds below the threshold set the bit; any usable second at/above
 * it clears the accumulator, and NOCUR_CLEAR_S such seconds in a row clear the bit. Stale and relay-off ticks neither count nor reset. Own
 * accumulator (guard 3's g3_noi_s also expires its latch at 30 s and has no 3 s/K4 conditions, and its behaviour must not change). Executor task only. */
#define NOCUR_ON_RUN_S 3.0f
#define NOCUR_K4_S 3.0f
#define NOCUR_SET_S 20.0f
#define NOCUR_CLEAR_S 20.0f
static GUARD3_NOINLINE void nocur_tick(uint8_t zi, const thermal_guard_input_t *gin, bool relay_cmd, float dt_s)
{
    if (!isfinite(dt_s) || dt_s <= 0.0f) return;
    const uint8_t bit = (uint8_t)(1u << zi);
    if (!relay_cmd) {
        s_exec.ncn_run_s[zi] = 0.0f;
        return;
    }
    s_exec.ncn_run_s[zi] += dt_s;
    if (!gin->ct_evidence || !isfinite(gin->ct_current_a)) return;
    s_exec.ncn_ok_mask |= bit;
    if (s_exec.ncn_run_s[zi] < NOCUR_ON_RUN_S || !(s_exec.k4_closed_s >= NOCUR_K4_S)) return;
    const float thr = gin->ct_weld_threshold_a;
    if (gin->ct_current_a >= thr) {
        s_exec.ncn_seen_mask |= bit;
        s_exec.ncn_acc_s[zi] = 0.0f;
        if (s_exec.ncn_mask & bit) {
            s_exec.ncn_clr_s[zi] += dt_s;
            if (s_exec.ncn_clr_s[zi] >= NOCUR_CLEAR_S) {
                s_exec.ncn_mask &= (uint8_t)~bit;
                s_exec.ncn_clr_s[zi] = 0.0f;
            }
        }
        return;
    }
    s_exec.ncn_clr_s[zi] = 0.0f;
    if (!(s_exec.ncn_seen_mask & bit)) {
        float norm = 0.0f;
        bool measured = false;
        /* the stored normal only says a calibrated sensor exists on this element; it is never used as a ratio or compared with the live current (an element may have been replaced) */
        if (!(zones_config_get_normal_current(zi, &norm, &measured) && measured && norm > 0.0f)) return;
    }
    s_exec.ncn_acc_s[zi] += dt_s;
    if (s_exec.ncn_acc_s[zi] >= NOCUR_SET_S) {
        s_exec.ncn_mask |= bit;
        if (s_g3.estop) s_exec.ncn_estop = true; /* the all-zones text names the E-stop as the likely cause */
    }
}

/* L3: a run start clears the whole notice state, for every zone (not only the zones of this run); advice from an earlier run never carries over. */
void profile_executor_ncn_run_start(void)
{
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        s_exec.ncn_run_s[zi] = 0.0f;
        s_exec.ncn_acc_s[zi] = 0.0f;
        s_exec.ncn_clr_s[zi] = 0.0f;
    }
    s_exec.ncn_mask = 0;
    s_exec.ncn_seen_mask = 0;
    s_exec.ncn_ok_mask = 0;
    EXEC_MASK_CLEAR(g4_stretch_mask, 0xFFu);
    EXEC_MASK_CLEAR(g4_prevon_mask, 0xFFu);
    EXEC_MASK_CLEAR(g4_seen_mask, 0xFFu);
    EXEC_MASK_CLEAR(g4_sample_mask, 0xFFu);
    EXEC_MASK_CLEAR(cts_mask, 0xFFu);
    for (uint8_t gz = 0; gz < MAX31856_CHANNEL_COUNT; gz++) s_exec.cts_s[gz] = 0.0f;
    for (uint8_t gz = 0; gz < MAX31856_CHANNEL_COUNT; gz++) { s_exec.g4_oncur_age_s[gz] = EXEC_G4_ONCUR_NONE; s_exec.g1nc_s[gz] = 0.0f; s_exec.g1nc_od[gz] = 0.0f; plateau_hist_reset(&s_exec.plateau[gz]); }
    s_exec.ncn_estop = false;
    stallend_reset(&s_exec.stall_end); /* STALLEND: the window is per firing (a resume starts it empty) */
    g4f_win_reset(); /* g4follow rule E: the current window is per firing (a resume starts it empty) */
}

/* WELD-REPORT (profile_executor_weld.h, docs/sim/WELD_REPORT_STUDY.md). One second of the stuck-on relay check: every active zone with its OWN usable current sensor (calibrated, unshared; a stale link
 * counts as a sensor with no evidence) is looked at; the zone relays are held off by apply_relay() while the start check runs. `k4_s` = how long K4 has been closed (a huge value at the end of a firing: K4 is
 * still held there). Executor task, s_exec.lock held, after guard3_ct_refresh(). Never reads a stored normal current. */
static GUARD3_NOINLINE int weld_exec_tick(float dt_s, float k4_s)
{
    if (s_exec.weld.phase == WELD_OFF) return WELD_CLEAR;
    uint8_t kind[WELD_ZONES] = { WELD_SENSOR_NONE, WELD_SENSOR_NONE, WELD_SENSOR_NONE };
    float cur[WELD_ZONES] = { 0.0f, 0.0f, 0.0f };
    uint8_t look = 0;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < WELD_ZONES; zi++) {
        if (!s_exec.zones[zi].active || s_exec.zones[zi].faulted || s_exec.zones[zi].monitor_only) continue;
        float c = 0.0f, thr = 0.0f;
        const g3ct_t ct = guard3_ct_probe_snap(&s_g3, zi, &c, &thr);
        if (ct == G3CT_NONE) continue;
        look |= (uint8_t)(1u << zi);
        kind[zi] = (ct == G3CT_OK) ? WELD_SENSOR_OK : WELD_SENSOR_STALE;
        cur[zi] = c;
    }
    return weld_step(&s_exec.weld, kind, cur, look, k4_s, dt_s);
}

/* WELD-REPORT: while the start check holds the zone relays off, the pulse is not running either: the same "decided OFF" rewind the load cap uses. Without it the 10 s minimum on-time counts from the start of the
 * window, so a hold that ends inside the pulse would leave a first pulse of a second or two on the contacts. Called after the check's own tick: on the tick that ends the check nothing is denied. s_exec.lock held. */
static GUARD3_NOINLINE void exec_weld_hold_pulses(bool want_relay_on[MAX31856_CHANNEL_COUNT], const bool relay_on_before[MAX31856_CHANNEL_COUNT], const uint32_t cycles_before[MAX31856_CHANNEL_COUNT])
{
    if (!weld_holding(&s_exec.weld)) return;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        if (!want_relay_on[zi]) continue;
        want_relay_on[zi] = false;
        heater_output_note_denied(&s_exec.zones[zi].heater_state, relay_on_before[zi], cycles_before[zi]);
    }
}

/* WELD-REPORT: arm the start check at a run start and at a resume (K4 was released by the pause). Armed only when some active zone has its own current sensor: a kiln without one waits not at all. The K4
 * timer restarts, so a start right after a stop cannot read the old firing's "K4 closed" as the new one's. s_exec.lock held. */
void exec_weld_arm_start(void)
{
    s_exec.weld.phase = WELD_OFF;
    s_exec.weld_end_pending = false;
    guard3_ct_refresh();
    bool any = false;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < WELD_ZONES; zi++) {
        float c = 0.0f, thr = 0.0f;
        if (!s_exec.zones[zi].active) { /* a zone this run does not use is not looked at: its notice stays (its relay would heat it as soon as K4 closes), unless the kiln has no such zone or relay any more: nothing could ever look at it again */
            uint8_t rm = 0;
            if (!zones_config_get_relay_mask(zi, &rm) || rm == 0u) s_exec.weld_notice_mask &= (uint8_t)~(1u << zi);
            continue;
        }
        if (!s_exec.zones[zi].monitor_only && guard3_ct_probe_snap(&s_g3, zi, &c, &thr) != G3CT_NONE) any = true;
        else s_exec.weld_notice_mask &= (uint8_t)~(1u << zi); /* used, but it cannot be checked any more: an old notice is not carried on */
    }
    if (!any) return;
    weld_arm(&s_exec.weld, WELD_START);
    s_exec.weld_end_pending = !s_exec.at_run; /* a firing (not an autotune) is checked again at its end */
    s_exec.k4_closed_s = 0.0f;
    s_exec.k4_seen = false;
}

/* WELD-REPORT: the plain-words text of the notice and of a refused start. ONE sentence shape for the web page, the LCD and the fault text. `name` = the zone's name (or NULL: "Zone n"). The LCD cuts a name to 8 characters. */
size_t exec_weld_text(char *out, size_t cap, const char *name)
{
    if (out == NULL || cap == 0) return 0;
    snprintf(out, cap, "%s: relay stuck on. Breaker off, replace relay", (name != NULL && name[0] != '\0') ? name : "Zone");
    return strlen(out);
}

/* WELD-REPORT: a stuck-on relay was found at the start: the run ends FAULTED with every relay off and K4 given back (the start is refused). Same teardown as exec_handle_mode_state_violation(). s_exec.lock held. */
static void exec_weld_refuse(uint8_t mask)
{
    s_exec.weld_notice_mask = (uint8_t)((s_exec.weld_notice_mask & (uint8_t)~s_exec.weld.clear_mask) | (mask & 0x07u)); /* a zone that was not looked at keeps its notice */
    uint8_t first = 0;
    while (first < WELD_ZONES && !(mask & (1u << first))) first++;
    char nm[16];
    char who[24];
    if (!(zones_config_get_name(first, nm, sizeof(nm)) && nm[0])) snprintf(nm, sizeof(nm), "Zone %u", (unsigned)first + 1u);
    snprintf(who, sizeof(who), "%.8s", nm);
    exec_enter_terminal_state(PROFILE_EXEC_FAULTED);
    char t[64];
    (void)exec_weld_text(t, sizeof(t), who);
    snprintf(s_exec.fault_reason, sizeof(s_exec.fault_reason), "%s. Not %s", t, s_exec.paused_run ? "resumed" : "started"); /* paused_run: set by a resume, cleared by a start */
    s_exec.fault_zone = (int8_t)first;
    s_exec.fault_guard = THERMAL_GUARD_TRIP_NONE;
    ESP_LOGE(PE_TAG, "WELD: zone mask 0x%02X reads current with every zone relay off after K4 closed: start refused", (unsigned)mask);
    force_all_relays_off();
    io_segs_force_all_off(false);
    release_profile_relay_claim();
}

/* WELD-REPORT: is there a reason to open K4 at once instead of finishing the end check? A Pico trip (the emergency stop is one), any fault source or a lost safety link; a zone relay whose OFF write failed or that is
 * on (a manual command after the end): K4 is then the only thing that takes the heat away, and the current says nothing about a stuck contact; another owner of the heat (autotune, sweep, sensor calibration); a safety
 * processor that restarted (its K4 is open, and the claim must not ask for it again or use up the "restarted" verdict that the next start has to see). */
static GUARD3_NOINLINE bool weld_end_must_open(bool pico_tripped)
{
    if (pico_tripped || s_exec.zone_off_pending_mask != 0u || relay_authority_on_blocked(s_exec.safety, NULL)) return true;
    if (heat_enable_test_claimant_held() || heat_enable_is_held(HEAT_ENABLE_CLAIMANT_AUTOTUNE)) return true;
    if (heat_enable_reboot_undecided() || heat_enable_reboot_hold()) return true;
    uint8_t zone_relays = 0;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) if (s_exec.zones[zi].active) zone_relays |= s_exec.zones[zi].relay_mask;
    return s_exec.io != NULL && (kiln_io_get_relay_shadow(s_exec.io) & zone_relays) != 0u;
}

static uint32_t ticks_to_ms(TickType_t ticks); /* defined below */
/* WELD-REPORT: the second way out of the end hold, from the watchdog task (2 s, s_exec.lock held): a control task that stopped ticking must not leave K4 closed behind a finished firing. */
#define WELD_END_BACKSTOP_MS 15000u /* over the 12 s window plus one slow tick */
static void exec_weld_end_backstop(bool must_open)
{
    if (!s_exec.weld_end_pending || s_exec.state != PROFILE_EXEC_DONE) return;
    if (!must_open && ticks_to_ms(xTaskGetTickCount() - s_exec.weld_end_since) < WELD_END_BACKSTOP_MS) return;
    s_exec.weld_end_pending = false;
    s_exec.weld.phase = WELD_OFF;
    heat_enable_release_backstop(HEAT_ENABLE_CLAIMANT_PROFILE);
}

/* WELD-REPORT: see profile_executor.h. Relays are off (DONE), so the ordering rule (relays before K4) holds. */
bool profile_executor_weld_end_cancel(void)
{
    if (s_exec.lock == NULL || xSemaphoreTake(s_exec.lock, pdMS_TO_TICKS(1000)) != pdTRUE) return false;
    const bool held = s_exec.weld_end_pending && s_exec.state == PROFILE_EXEC_DONE;
    exec_weld_end_backstop(true);
    xSemaphoreGive(s_exec.lock);
    return held;
}

/* WELD-REPORT: the end of a firing. Called every not-RUNNING tick (1 s, s_exec.lock held). release_profile_relay_claim() leaves K4 held at a DONE end of a checked firing (weld_end_pending); here the zones, commanded
 * off, are looked at for at most the window (real time: a slow tick counts for what it took), then K4 is given back. Nothing indicates current at the first look: no delay at all. Returns true while K4 is still being held. */
static GUARD3_NOINLINE bool exec_weld_end_tick(bool pico_tripped)
{
    if (!s_exec.weld_end_pending) return false;
    if (s_exec.state == PROFILE_EXEC_PAUSED) return false; /* a pause gave K4 back already */
    if (s_exec.state != PROFILE_EXEC_DONE) { s_exec.weld_end_pending = false; s_exec.weld.phase = WELD_OFF; return false; }
    if (weld_end_must_open(pico_tripped)) { s_exec.weld_end_pending = false; s_exec.weld.phase = WELD_OFF; return false; }
    if (s_exec.weld.phase == WELD_OFF) weld_arm(&s_exec.weld, WELD_END);
    guard3_ct_refresh();
    const TickType_t weld_now = xTaskGetTickCount();
    const float weld_dt_s = (float)ticks_to_ms(weld_now - s_exec.weld_end_prev) / 1000.0f;
    s_exec.weld_end_prev = weld_now;
    const int v = weld_exec_tick(weld_dt_s, 1.0e9f);
    if (v == WELD_PENDING) return true;
    s_exec.weld_end_pending = false;
    if (v == WELD_STUCK) {
        s_exec.weld_notice_mask |= (uint8_t)(s_exec.weld.stuck_mask & 0x07u);
        ESP_LOGE(PE_TAG, "WELD: zone mask 0x%02X still reads current with every zone relay off at the end of the firing", (unsigned)s_exec.weld.stuck_mask);
    }
    return false; /* the caller's idle backstop gives the claim back in this same tick: K4 opens (relays are off, ordering rule) */
}

/* G12: when guard 1 trips a zone whose "no current" notice is set, say so in plain words (the trip decision is unchanged). */
static GUARD3_NOINLINE void nocur_note_trip(uint8_t zi, thermal_guard_state_t *gs)
{
    if (gs->reason != THERMAL_GUARD_TRIP_HEATING_FAILED || !(s_exec.ncn_mask & (1u << zi))) return;
    const size_t n = strlen(gs->detail);
    static const char add[] = "; no element current is flowing";
    if (n + sizeof(add) <= sizeof(gs->detail)) memcpy(gs->detail + n, add, sizeof(add));
}

/* NOCTHOT (docs/sim/NOCTHOT_STUDY.md): a zone that never delivered a usable current sample this run (g4_sample_mask, set by guard3_ct_apply just before) gets guard 1's current relief without its current
 * clause, for at most EXEC_NOCTHOT_LIMIT_S of run time spent at the rail (commanded duty >= 0.85) at or above 600 C; after that guard 1 trips as before (and plateau_trip_ok decides finish short or fault).
 * H1 (review of 2026-12-26, docs/sim/NOCTHOT_STUDY.md 9): the relief only holds while the whole kiln is near its limit: the running mean (time constant EXEC_NOCTHOT_DUTY_TAU_S, about guard 1's window) of the
 * commanded duty of the zone's HIGHEST peer (g1nc_od; second review 2026-12-27, M4: the mean of the peers sat on a knife edge on a healthy kiln whose hotter middle zone balances at 0.66 to 0.76) must be at least EXEC_NOCTHOT_PEER_DUTY. A thermocouple that reads low (stuck, sliding) makes its zone run at full power while the peers, at their setpoint, throttle:
 * then thermal_guard_input_t.g1_peers_low is set and guard 1 judges as without the relief. A zone WITH a current sample is not touched (its relief cannot be told from a weak element of a kiln with a sensor). */
static GUARD3_NOINLINE void nocthot_note(thermal_guard_input_t *gin, uint8_t zi, float dt_s, float peer_duty_max)
{
    gin->g1_no_ct = false;
    gin->g1_peers_low = false;
    if (s_exec.at_run || (s_exec.g4_sample_mask & (uint8_t)(1u << zi)) != 0u) return;
    const bool live = s_exec.state == PROFILE_EXEC_RUNNING && isfinite(dt_s) && dt_s > 0.0f;
    if (live) {
        const float od = isfinite(peer_duty_max) ? peer_duty_max : 0.0f;
        s_exec.g1nc_od[zi] += (od - s_exec.g1nc_od[zi]) * (dt_s / (dt_s + EXEC_NOCTHOT_DUTY_TAU_S));
        if (gin->commanded_duty >= 0.85f && isfinite(gin->measurement_c) && gin->measurement_c >= 600.0f && s_exec.g1nc_s[zi] < EXEC_NOCTHOT_LIMIT_S) s_exec.g1nc_s[zi] += dt_s;
    }
    const bool held_off = s_exec.g1nc_s[zi] < EXEC_NOCTHOT_LIMIT_S && s_exec.g1nc_od[zi] >= EXEC_NOCTHOT_PEER_DUTY;
    gin->g1_no_ct = held_off;
    gin->g1_peers_low = !held_off; /* no relief (the zone judges as on dev) when the limit is used up or the peers throttle */
}

/* TCTWO-ALONE: runs down the hour of memory after one zone was alone with a working thermocouple (its own frame keeps this off the executor task entry's stack). */
static GUARD3_NOINLINE void g1_alone_tick(float dt_s)
{
    if (s_exec.g1_alone_left_s > 0.0f && (s_exec.g1_alone_left_s -= dt_s) <= 0.0f) s_exec.g1_alone_lost = 0u;
}
/* g3lag: fills the guard 3 context of the guard input for zone zi (its own noinline frame keeps these locals off the
 * executor task entry's stack). temp_c is the zone's raw reading; exempt[] the on/off and monitor-only zones. */
static GUARD3_NOINLINE void guard3_fill_input(thermal_guard_input_t *gin, uint8_t zi, float temp_c, float dt_s,
                                              const bool exempt[MAX31856_CHANNEL_COUNT])
{
    const zone_runtime_t *z = &s_exec.zones[zi];
    gin->response_time_s = guard3_response_time(z, zi);
    gin->full_power_rate_c_per_min = guard3_full_power_rate(z, temp_c, s_exec.ambient_c);
    gin->natural_cool_rate_c_per_min = exec_zone_natural_cool_rate(z, temp_c, s_exec.ambient_c);
    gin->natural_cool_rate_tail_c_per_min = exec_zone_natural_cool_rate_tail(z, temp_c, s_exec.ambient_c);
    s_exec.guard_sp_c[zi] = gin->setpoint_c - gin->cal_offset_c; /* g1ct G-P: peers judge each other against their own effective setpoint, in the frame of peer_c (raw readings): without the offset an offset of -8 C or more read as over-fired and took the relief away */
    gin->peer_setpoint_c = s_exec.guard_sp_c;
    gin->g1_alone_ok = exec_g1_alone_ok(zi, temp_c); /* TCTWO-ALONE */
    float dsum = 0.0f;
    float dmax = 0.0f; /* NOCTHOT M4: the highest peer's commanded duty (a faulted peer reads its own duty, 0 once it is off) */
    int dn = 0;
    int dn_plan = 0;
    for (uint8_t zj = 0; zj < MAX31856_CHANNEL_COUNT; zj++) {
        if (zj == zi || !s_exec.zones[zj].active || exempt[zj]) continue; /* L1: on/off and monitor-only zones are not coupled heat */
        float d = s_exec.zones[zj].duty;
        dsum += isfinite(d) ? d : 0.0f;
        if (isfinite(d) && d > dmax) dmax = d;
        dn++;
        /* G3PLANRISE: a faulted zone gives no heat and is no evidence the plan is being heated; a zone at zero duty still counts (it may be driven earlier in the window) */
        if (!s_exec.zones[zj].faulted) dn_plan++;
    }
    gin->other_zones_duty = dn > 0 ? dsum / (float)dn : 0.0f;
    gin->g3_one_zone = dn == 0 && !s_exec.at_run; /* G3CATCH */
    gin->g3_neighbours = dn_plan > 0 && !s_exec.at_run; /* G3PLANRISE: not in an autotune run (its ramp follows the wizard maximum) */
    /* rtct: while the forced CT window holds the relay off the heater decision is not relay-on time (the hold is decided later this tick, after this fill) */
    guard3_ct_apply(&s_g3, gin, zi, z->heater_state.relay_on && !ridethru_window_open(z), z->relay_commanded_on, dt_s);
    nocthot_note(gin, zi, dt_s, dmax);
    nocur_tick(zi, gin, z->relay_commanded_on, dt_s);
}

/* atrelayct: guard 3's CT evidence for the autotune engine (its own task; its own snapshot s_g3_at, one refresh per engine tick). The per-zone
 * state is the executor's (s_exec.g3_on_a / g3_noi_s / ctn_*), so the executor bring-up phase hands over to the relay phase without a gap: the latch
 * (a CT that showed on-current this session) and the drift window carry across, and the status keeps reporting the notice. The executor is idle
 * (or runs other zones) while the engine drives: the two tasks write DIFFERENT zones' arrays, and the shared drift mask byte is updated bit-atomically (CTN_MASK_SET/CLEAR). */
void profile_executor_at_g3_phase_begin(uint8_t zone_mask, bool carry)
{
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        if (!(zone_mask & (1u << zi))) continue;
        s_exec.ctn_stretch_s[zi] = 0.0f; /* the relay switched at the hand-over: the 2 s sensor settle applies again */
        s_exec.ncn_run_s[zi] = 0.0f;
        if (carry) continue;
        s_exec.ncn_acc_s[zi] = 0.0f;
        s_exec.ncn_clr_s[zi] = 0.0f;
        s_exec.g3_on_a[zi] = 0.0f;
        s_exec.g3_noi_s[zi] = 0.0f;
        s_exec.ctn_on_s[zi] = 0.0f;
        s_exec.ctn_as[zi] = 0.0f;
        s_exec.ctn_mean_a[zi] = 0.0f;
    }
    if (!carry) {
        CTN_MASK_CLEAR((uint8_t)zone_mask);
        s_exec.ncn_mask &= (uint8_t)~zone_mask;
        s_exec.ncn_seen_mask &= (uint8_t)~zone_mask;
        s_exec.ncn_ok_mask &= (uint8_t)~zone_mask;
        EXEC_MASK_CLEAR(g4_stretch_mask, zone_mask);
        EXEC_MASK_CLEAR(g4_prevon_mask, zone_mask);
        EXEC_MASK_CLEAR(g4_seen_mask, zone_mask);
        EXEC_MASK_CLEAR(g4_sample_mask, zone_mask);
        EXEC_MASK_CLEAR(cts_mask, zone_mask); /* SENSOR-SILENT: a new session without an executor run in front (single-zone autotune) does not inherit the last firing's notice */
        for (uint8_t gz = 0; gz < MAX31856_CHANNEL_COUNT; gz++) if (zone_mask & (1u << gz)) s_exec.cts_s[gz] = 0.0f;
        for (uint8_t gz = 0; gz < MAX31856_CHANNEL_COUNT; gz++) if (zone_mask & (1u << gz)) { s_exec.g4_oncur_age_s[gz] = EXEC_G4_ONCUR_NONE; s_exec.g1nc_s[gz] = 0.0f; s_exec.g1nc_od[gz] = 0.0f; plateau_hist_reset(&s_exec.plateau[gz]); }
    }
}
void profile_executor_at_g3_refresh(void)
{
    guard3_snap_refresh(&s_g3_at);
}
void profile_executor_at_g3_evidence(thermal_guard_input_t *gin, uint8_t zi, bool relay_on, float dt_s)
{
    if (zi >= MAX31856_CHANNEL_COUNT) return;
    guard3_ct_apply(&s_g3_at, gin, zi, relay_on, relay_on, dt_s);
}

static int16_t history_pack_temp(float c)
{
    if (isnan(c)) {
        return HISTORY_TEMP_INVALID;
    }
    float dc = c * 10.0f;
    if (dc > 32767.0f) dc = 32767.0f;
    if (dc < -32767.0f) dc = -32767.0f; /* -32768 is the NaN sentinel, don't collide with it */
    return (int16_t)(dc >= 0.0f ? dc + 0.5f : dc - 0.5f);
}

static float history_unpack_temp(int16_t dc)
{
    return (dc == HISTORY_TEMP_INVALID) ? NAN : (float)dc / 10.0f;
}

static int16_t history_pack_lead(float lead_c)
{
    if (isnan(lead_c)) return 0;
    float cdc = lead_c * 100.0f;
    const float lim = TC_LAG_COMP_MAX_CORR_C * 100.0f; /* the controller clamps the lead to this */
    if (cdc > lim) cdc = lim;
    if (cdc < -lim) cdc = -lim;
    return (int16_t)(cdc >= 0.0f ? cdc + 0.5f : cdc - 0.5f);
}

static uint8_t history_pack_duty(float duty)
{
    if (isnan(duty)) {
        return HISTORY_DUTY_INVALID;
    }
    float pct = duty * 100.0f;
    if (pct < 0.0f) pct = 0.0f;
    if (pct > 100.0f) pct = 100.0f;
    return (uint8_t)(pct + 0.5f);
}

/* histlead: what one history/trace sample stores for a zone: the MEASURED (calibrated, not lag-compensated) reading, which is what
 * the dashboard tiles show, and the lag lead; the controller's value is the sum. An invalid reading is NaN with lead 0. */
static inline void history_sample_zone(const zone_runtime_t *z, float *measured_c, float *lead_c)
{
    *measured_c = z->actual_valid ? z->actual_cal_c : NAN;
    *lead_c = z->actual_valid ? z->tc_lag_corr_c : 0.0f;
}

/* elapsed/desired are shared across every zone in the run (one ramp,
 * TODO.md 6A.5); actual/duty/guard are per zone -- inactive_mask marks which
 * indices of the fixed-size per-zone arrays below have nothing this run
 * (bit set = zone not in play), so they pack as HISTORY_TEMP_INVALID/
 * HISTORY_DUTY_INVALID/0 rather than stale data from a previous run's
 * zone_mask. */
static void history_pack(history_slot_t *slot, uint32_t elapsed_s, float desired_c,
                         const float *actual_c, const float *lead_c, const float *duty, const uint8_t *guard,
                         uint8_t inactive_mask)
{
    uint32_t periods = elapsed_s / HISTORY_SAMPLE_PERIOD_S;
    slot->elapsed_periods = (periods > UINT16_MAX) ? UINT16_MAX : (uint16_t)periods;
    slot->desired_dc = history_pack_temp(desired_c);
    /* This sample's own zone_mask, not the executor's current-run one read
     * back later -- see history_slot_t's doc comment (profile_executor_
     * internal.h) for why. inactive_mask is already exactly "not in this
     * run's zone_mask" (see this function's caller), so the active mask is
     * just its complement over HISTORY_ZONE_COUNT bits. */
    slot->zone_mask = (uint8_t)(~inactive_mask & ((1u << HISTORY_ZONE_COUNT) - 1u));
    for (uint8_t zi = 0; zi < HISTORY_ZONE_COUNT; zi++) {
        if (inactive_mask & (1u << zi)) {
            slot->actual_dc[zi] = HISTORY_TEMP_INVALID;
            slot->lead_cdc[zi] = 0;
            slot->duty_pct[zi] = HISTORY_DUTY_INVALID;
            slot->guard[zi] = 0;
        } else {
            slot->actual_dc[zi] = history_pack_temp(actual_c[zi]);
            slot->lead_cdc[zi] = history_pack_lead(lead_c[zi]);
            slot->duty_pct[zi] = history_pack_duty(duty[zi]);
            slot->guard[zi] = guard[zi];
        }
    }
}

void history_unpack(const history_slot_t *slot, profile_history_entry_t *out)
{
    out->elapsed_s = (uint32_t)slot->elapsed_periods * HISTORY_SAMPLE_PERIOD_S;
    out->desired_c = history_unpack_temp(slot->desired_dc);
    for (uint8_t zi = 0; zi < HISTORY_ZONE_COUNT; zi++) {
        out->actual_c[zi] = history_unpack_temp(slot->actual_dc[zi]);
        out->lead_c[zi] = (slot->actual_dc[zi] == HISTORY_TEMP_INVALID) ? NAN : (float)slot->lead_cdc[zi] / 100.0f;
        out->duty[zi] = (slot->duty_pct[zi] == HISTORY_DUTY_INVALID) ? NAN : (float)slot->duty_pct[zi] / 100.0f;
        out->guard[zi] = slot->guard[zi];
    }
    out->zone_mask = slot->zone_mask;
}

/* ---- small helpers -------------------------------------------------------- */

static uint32_t ticks_to_s(TickType_t ticks)
{
    return (uint32_t)(ticks / configTICK_RATE_HZ);
}

static uint32_t ticks_to_ms(TickType_t ticks)
{
    return (uint32_t)ticks * (1000u / configTICK_RATE_HZ);
}
static uint32_t pc_link_abort_silence_ms(void)
{
    float cfg_ms = 0.0f;
    if (zones_config_get_pc_link_abort_silence_ms(&cfg_ms) && cfg_ms > 0.0f) {
        return (uint32_t)cfg_ms;
    }
    return PROFILE_EXECUTOR_PC_LINK_ABORT_SILENCE_MS;
}

/* cool_slow evidence: one measured-temperature reference per zone, judged every COOL_SLOW_WINDOW_S of RUNNING ticks. Falling = the
 * measured reading is at least COOL_SLOW_FALL_C below the reference for two consecutive windows (one flat or rising window resets it). No reference yet (first window, after a sensor outage, run start,
 * pause or resume) = not falling. noinline: the control tick's frame is at its stack budget. */
#define COOL_SLOW_WINDOW_S 120.0f
#define COOL_SLOW_FALL_C 0.3f
#if defined(__GNUC__)
__attribute__((noinline))
#endif
static void exec_cool_slow_step(zone_runtime_t *z, float dt_s)
{
    if (!isfinite(z->actual_cal_c)) {
        z->cs_ref_valid = false;
        z->cs_falling = false;
        z->cs_falling_n = 0;
        return;
    }
    if (!z->cs_ref_valid) {
        z->cs_ref_c = z->actual_cal_c;
        z->cs_ref_age_s = 0.0f;
        z->cs_ref_valid = true;
        z->cs_falling = false;
        z->cs_falling_n = 0;
        return;
    }
    z->cs_ref_age_s += dt_s;
    if (z->cs_ref_age_s >= COOL_SLOW_WINDOW_S) {
        if ((z->cs_ref_c - z->actual_cal_c) >= COOL_SLOW_FALL_C) {
            if (z->cs_falling_n < 2u) z->cs_falling_n++;
        } else {
            z->cs_falling_n = 0;
        }
        z->cs_falling = z->cs_falling_n >= 2u; /* two consecutive falling windows to turn on (noise), one non-falling to turn off */
        z->cs_ref_c = z->actual_cal_c;
        z->cs_ref_age_s = 0.0f;
    }
}

static void reload_config_if_changed(void)
{
    uint32_t gen = zones_config_generation();
    if (gen == s_exec.config_generation) {
        return;
    }
    uint32_t prev = s_exec.config_generation;
    s_exec.config_generation = gen;

    uint8_t rechecked = 0;
    uint8_t changed_mask = 0;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        if (!s_exec.zones[zi].active) continue;
        rechecked++;
        if (reload_zone_config(zi)) {
            changed_mask |= (uint8_t)(1u << zi);
        }
    }

    /* Logged even when changed_mask is 0 -- an edit to a zone this run isn't
     * driving, or to a field the executor doesn't consume (a zone name, the
     * calibration offset, which is read fresh every tick anyway), still moves
     * the generation, and the operator log should show that settings were
     * touched during a firing at all, not only when it altered this run. */
    ESP_LOGI(PE_TAG, "config reloaded mid-run (TODO.md 6A.7): generation %lu -> %lu, %u active zone(s) re-read, "
                  "zones changed 0x%02X",
             (unsigned long)prev, (unsigned long)gen, rechecked, changed_mask);
}

/* coolgate: a live edit of the RUNNING segment is judged the way the executor will ramp it, against the live setpoint
 * (target_c), not the previous programmed target: a segment that will climb must respect the zone ceiling. noinline: the
 * pickup frame is at its stack budget. Returns true (and fills err) when refused. Caller holds s_exec.lock. */
static GUARD3_NOINLINE bool live_edit_running_over_ceiling(const profile_t *cand, char *err, size_t cap)
{
    uint8_t si = s_exec.segment_index;
    if (si >= cand->segment_count || cand->segments[si].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) return false;
    float rate = cand->segments[si].ramp_c_per_hr;
    if (rate <= 0.0f || !profile_seg_rises(s_exec.target_c, cand->segments[si].target_c)) return false;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        float c = 0.0f;
        if (!(cand->zone_mask & (1u << zi)) || zone_is_monitor_only(zi)) continue;
        zones_config_get_max_ramp(zi, &c);
        if (rate > c) {
            snprintf(err, cap, "running segment %u would heat at %.0f" UT_DELTA "/hr, over zone %u's %.0f" UT_DELTA "/hr ceiling", (unsigned)si + 1u, (double)rate, zi, (double)c);
            return true;
        }
    }
    return false;
}

static bool live_pickup_validate_hard(void *ctx, const profile_t *candidate, char *err_msg, size_t err_cap)
{
    (void)ctx;
    return profiles_validate_candidate(candidate, PROFILE_VALIDATE_HARD, NULL, 0, err_msg, err_cap);
}

/* Fuzzy gain scheduling is frozen (plain cfg gains) in an adaptive-tune harvest window and for the whole of an
 * executor autotune run (E3g: bootstrap gains stay exactly as set, Q7). */
static bool exec_fuzzy_harvest_freeze(uint8_t zi)
{
    return s_exec.at_run || (s_exec.dwelling && adaptive_tune_get_enabled(zi));
}

/* Dwell-credit accrual for one zone. WP6b: "behind schedule" is measured against min(shared, own) (a positive trim never makes a zone
 * look more behind; a negative-trim zone sitting on its own setpoint is not behind). seg_target_c, not s_exec.target_c: the segment's own
 * final target, not the still-interpolating commanded value -- see ramp_assist_dwell_credit_tick()'s doc comment
 * (profile_executor_internal.h). Called with s_exec.lock held, zone active, not faulted, not monitor-only. */
static void exec_credit_zone_tick(uint8_t zi, bool credit_ramping_now, float seg_target_c, float dt_s)
{
    bool behind_schedule_now = (s_exec.zones[zi].actual_c < exec_zone_arrival_ref_c(&s_exec.zones[zi], s_exec.target_c));
    ramp_assist_dwell_credit_tick(&s_exec.zones[zi], credit_ramping_now, behind_schedule_now, seg_target_c, dt_s);
}

/* WP7a (docs/WITNESS_CONE.md sec 4.6): ramp-assist dwell credit is never spent on the witness segment (it would count approach heat
 * work twice, and a record-only "no change" says the scheduled hold is right). Banking is unaffected; only the SPEND is forced to 0.
 * Caller holds s_exec.lock. seg_idx is a segment index of the running profile. */
/* weaktop: the segment the stepping works on. After a rule end lowered the shared target (s_exec.wzr_lowered), a later ZONE_RAMP segment runs with an effective target of
 * min(programmed, lowered) and its programmed dwell, until the first one whose programmed target is at or below the lowered target (the plan is then followed normally).
 * No segment is dropped and no rise is ever commanded. A file-scope copy keeps the executor task's frame (its stack budget is at the ceiling) unchanged. */
static profile_segment_t s_seg_eff;
static const profile_segment_t *exec_eff_seg(void)
{
    const profile_segment_t *p = &s_exec.profile.segments[s_exec.segment_index];
    if (!s_exec.wzr_lowered || p->seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) return p;
    if (p->target_c <= s_exec.wzr_lowered_c) { s_exec.wzr_lowered = false; return p; }
    s_seg_eff = *p;
    s_seg_eff.target_c = s_exec.wzr_lowered_c;
    return &s_seg_eff;
}

/* COOLING M1: what the firing is doing this tick, from the REAL plan segment: heating = the shared setpoint climbs towards the segment's target (also
 * while a ramp-lock wait holds it back: the wait counts to the segment's kind), cooling = it falls (also a descending dwell that still waits for a
 * too-hot zone to come down), hold = a dwell or a relay segment. Read-only (exec_eff_seg() has side effects). Caller holds s_exec.lock. */
static runk_kind_t exec_run_kind(void)
{
    if (s_exec.segment_index >= s_exec.profile.segment_count) return RUNK_HOLD;
    const profile_segment_t *p = &s_exec.profile.segments[s_exec.segment_index];
    if (p->seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) return RUNK_HOLD;
    if (s_exec.dwelling) return (s_exec.dwell_arrived_hot && !s_exec.hold_clock_started) ? RUNK_COOL : RUNK_HOLD;
    return p->target_c >= s_exec.target_c ? RUNK_HEAT : RUNK_COOL;
}

/* COOLING M1: the run-length list as "[kind,seconds,...]" text for /api/profile_exec (lock-brief, no struct copy). */
size_t profile_executor_get_run_kinds_json(char *buf, size_t cap)
{
    if (s_exec.lock == NULL || buf == NULL) return 0;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const size_t n = runk_json(&s_runk, buf, cap);
    xSemaphoreGive(s_exec.lock);
    return n;
}

/* HOLD60-COLD (docs/sim/HOLD60_STUDY.md): a firing never spends dwell credit. A healthy kiln reads 0.5 to 1.5 C under its setpoint for the whole hold, so the credit grew about one second per second
 * and cut every hold to about half: a 60 min peak hold ended after 33 min, 0.6 cone cold, a 60 min hold at a lower temperature after about 37 min. The peak hold ends by its own heat work (exec_hold_heat_tick) or its
 * time, every other hold by its time. True for the whole run, so a hold in progress can never jump to a credited end. Only an executor autotune run still passes (its holds are open-ended or below the
 * cone table, where no credit is banked). */
static bool exec_credit_suppressed(uint8_t seg_idx)
{
    return !s_exec.at_run || exec_witness_segment(&s_exec, seg_idx);
}

/* The total credit spend against this dwell: ramp_assist_dwell_credit_total_spend_s(), or 0 in every firing (exec_credit_suppressed). Evaluated every tick, so a
 * credited end already in progress moves back to nominal the tick the segment is named (suppression can only lengthen a hold). */
static float exec_dwell_credit_total_spend_s(uint8_t seg_idx)
{
    if (exec_credit_suppressed(seg_idx)) return 0.0f;
    return ramp_assist_dwell_credit_total_spend_s(&s_exec, s_exec.dwell_credit_applied_s, s_exec.dwell_credit_cap_s);
}

/* WP7a (plan sec 3.6): a zone's first valid reading of the run can arrive after run start; re-evaluate the hot start with it (only ever
 * upgrades false -> true; the other inputs were false at run start, else it would already be hot). Caller holds s_exec.lock. */
static void exec_witness_hot_start_tick(void)
{
    if (s_exec.witness.hot_start) return;
    float fr[WITNESS_REC_ZONES];
    bool any = false;
    for (uint8_t zi = 0; zi < WITNESS_REC_ZONES; zi++) {
        fr[zi] = NAN;
        if (zi >= MAX31856_CHANNEL_COUNT) continue;
        const zone_runtime_t *z = &s_exec.zones[zi];
        if (!z->active || !z->actual_valid || isnan(z->actual_c) || !isnan(s_exec.witness.first_reading_c[zi])) continue;
        fr[zi] = z->actual_cal_c;
        any = true;
    }
    if (any) (void)witness_rec_hot_start_update(&s_exec.witness, false, false, false, fr);
}

/* Per-zone run scoring: firing-stats accumulation and the adaptive_tune dwell harvest. E3g (Q16): an executor
 * autotune run is neither scored nor harvested. Called with s_exec.lock held, zone active and not monitor-only. */
static void exec_score_zone_tick(uint8_t zi, float dt_s)
{
    if (s_exec.at_run) return;
    firing_stats_zone_tick(&s_exec.zones[zi], exec_zone_own_ref_c(&s_exec.zones[zi], s_exec.target_c), s_exec.dwelling, s_exec.total_elapsed_s,
                           s_exec.segment_index, dt_s);
    /* PID_EXPANSION_PLAN.md Phase 7d, Layer 1: harvest one dwell observation per settled dwell, opt-in per zone,
     * off by default -- see adaptive_tune.c's own doc comment. */
    adaptive_tune_zone_tick(zi, s_exec.zones[zi].actual_cal_c, s_exec.zones[zi].actual_valid, s_exec.zones[zi].duty,
                            s_exec.dwelling, s_exec.ambient_c, dt_s);
}

/* docs/LIVE_PROFILE_EDIT.md pass 1, section 3/7: same one-counter-per-
 * tick poll shape as reload_config_if_changed() just above, called
 * immediately alongside it for the same "every edit lands at one known
 * point in the tick" reason. Only RUNNING adopts a swap (plan section 3) --
 * PAUSED/FAULTED runs have no control math for a swap to stay bumpless
 * against, and per owner decision 4 editing is still ALLOWED while paused or
 * faulted, it just doesn't take effect until the run is RUNNING again, at
 * which point this same poll picks it up (the generation counter does not
 * reset just because a tick was skipped). */
/* HIGH-2 (review) fix: this is called from executor_task_entry() OUTSIDE
 * s_exec.lock (see call site) -- heap_caps_malloc(), live_profile_load_
 * working_for_origin() (blocking NVS read) and live_pickup_validate_hard()
 * (takes the zones-config lock) must never run while s_exec.lock is held
 * (CLAUDE.md: "never hold a module lock across a blocking producer call").
 * The lock is taken twice, briefly: once up front to snapshot just enough
 * to decide whether there is anything to do, and once at the end to
 * re-check state/segment_index (which can move while unlocked -- a pause, a
 * segment advance, even a warm-started new run) and perform the window
 * check + swap. HARD-validate is done in the UNLOCKED middle section, ahead
 * of the (locked) window check, so its order relative to the window check
 * is reversed from a lock-once implementation -- both are still evaluated
 * before any generation advance or adoption decision is made, so this is
 * cosmetic, not a behavior change. */
static void reload_live_profile_if_changed(void)
{
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    uint32_t gen = live_profile_generation();
    bool gen_changed = (gen != s_exec.live_edit_generation);
    uint8_t profile_id = s_exec.profile_id;
    /* E3g: an executor autotune run is RAM-only and never adopts a live edit (it has no stored origin). */
    bool running_now = (s_exec.state == PROFILE_EXEC_RUNNING) && !s_exec.at_run;
    xSemaphoreGive(s_exec.lock);

    if (!gen_changed) {
        return;
    }
    if (!running_now) {
        /* HIGH-1: cheap early-out while PAUSED/FAULTED -- do NOT touch
         * s_exec.live_edit_generation (leaving it unconsumed is the whole
         * fix: the tick that finds RUNNING again re-observes this same
         * generation as still-new and does the real work then). Avoids
         * spending a malloc/NVS-read/HARD-validate on every tick of a
         * possibly long pause for an edit that cannot be adopted yet
         * anyway -- the locked re-check in the RUNNING path below still
         * exists to catch the state changing WHILE this function is
         * unlocked, which this early check cannot. */
        return;
    }

    /* Heap-allocated, not a stack local: check_executor_task_stack_budget.ps1's
     * ceiling (executor_task_entry's own reachable stack) is exceeded once
     * this profile_t-sized candidate sits on top of live_profile_load_
     * working()'s own internal decode buffer and profile_decode_blob()'s
     * frame further down the same call chain. Same established pattern as
     * profile_executor_firing_stats.c's firing_stats_persist()/
     * firing_stats_load() (heap_caps_malloc() + free() on every return
     * path, never a bigger stack) -- freed before every return below.
     * Internal DRAM: this path reads NVS via hal_kv, same reasoning as
     * firing_stats_load()'s own MALLOC_CAP_INTERNAL comment. */
    profile_t *candidate = heap_caps_malloc(sizeof(*candidate), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (candidate == NULL) {
        ESP_LOGE(PE_TAG, "reload_live_profile_if_changed: malloc(%u) failed -- live edit not adopted this tick",
                 (unsigned)sizeof(*candidate));
        /* HIGH-1: transient, not a definitive answer -- do NOT consume gen. */
        return;
    }

    /* MEDIUM-1 (review): refuses a pending record left over from a
     * DIFFERENT run's undecided edit (foreign origin_id) as well as "no
     * pending edit at all". HIGH (review, 2026-09-19): unlike a genuinely
     * TRANSIENT load failure, NONE_FOR_ORIGIN IS a definitive verdict about
     * the persisted state (there is nothing pending for this run's
     * origin_id at all right now), so it DOES consume the generation --
     * otherwise a live_profile_clear() (discard/save-as/overwrite) that
     * leaves no pending record behind bumps live_profile_generation() once,
     * and this poll re-observes that same bump as "still new" on every
     * future tick forever, spending a malloc + blocking NVS read on the
     * control task each time for an edit that will never exist to adopt. */
    live_profile_load_result_t load_result = live_profile_load_working_for_origin(profile_id, candidate);
    if (load_result != LIVE_PROFILE_LOAD_OK) {
        free(candidate);
        profile_live_pickup_poll_outcome_kind_t load_kind;
        switch (load_result) {
        case LIVE_PROFILE_LOAD_NONE_FOR_ORIGIN:
            load_kind = PROFILE_LIVE_PICKUP_POLL_NOT_APPLICABLE;
            break;
        case LIVE_PROFILE_LOAD_PERMANENT:
            load_kind = PROFILE_LIVE_PICKUP_POLL_LOAD_PERMANENT;
            break;
        case LIVE_PROFILE_LOAD_TRANSIENT:
        default:
            load_kind = PROFILE_LIVE_PICKUP_POLL_LOAD_TRANSIENT;
            break;
        }
        if (profile_live_pickup_should_advance_generation(load_kind, PROFILE_LIVE_PICKUP_OK)) {
            xSemaphoreTake(s_exec.lock, portMAX_DELAY);
            s_exec.live_edit_generation = gen;
            if (load_kind == PROFILE_LIVE_PICKUP_POLL_LOAD_PERMANENT) {
                /* Pass-3 review fix: live_profile.c already logged the
                 * specific reason at ESP_LOGE when it made this call; record
                 * a refusal here too so GET /api/profile/live's operator-
                 * facing view (MEDIUM-3's mechanism) surfaces it, rather than
                 * this generation silently vanishing the way the original
                 * bug made every unloadable pending edit disappear. */
                s_exec.live_edit_last_refusal.valid = true;
                s_exec.live_edit_last_refusal.generation = gen;
                s_exec.live_edit_last_refusal.result = PROFILE_LIVE_PICKUP_REFUSED_INVALID;
                snprintf(s_exec.live_edit_last_refusal.err_msg, sizeof(s_exec.live_edit_last_refusal.err_msg),
                         "pending live edit could not be loaded (see log) -- discarded");
            }
            xSemaphoreGive(s_exec.lock);
        }
        /* LOAD_TRANSIENT: leave the generation unconsumed so the next tick
         * retries the load. */
        return;
    }

    char err_msg[128];
    bool candidate_valid = live_pickup_validate_hard(NULL, candidate, err_msg, sizeof(err_msg));

    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    profile_live_pickup_poll_outcome_kind_t kind;
    profile_live_pickup_result_t result = PROFILE_LIVE_PICKUP_OK;
    if (s_exec.state != PROFILE_EXEC_RUNNING || s_exec.profile_id != profile_id) {
        /* HIGH-1: PAUSED/FAULTED (or this run ended/changed) since the
         * unlocked section started -- leave the generation unconsumed so
         * whichever future tick finds RUNNING again for the right run picks
         * this same edit back up (owner decision 4: editing while paused is
         * allowed, it just doesn't apply until resumed). */
        kind = PROFILE_LIVE_PICKUP_POLL_NOT_RUNNING;
    } else if (!candidate_valid) {
        kind = PROFILE_LIVE_PICKUP_POLL_CHECKED;
        result = PROFILE_LIVE_PICKUP_REFUSED_INVALID;
    } else if (live_edit_running_over_ceiling(candidate, err_msg, sizeof(err_msg))) {
        kind = PROFILE_LIVE_PICKUP_POLL_CHECKED;
        result = PROFILE_LIVE_PICKUP_REFUSED_INVALID;
    } else if (live_edit_check_window(&s_exec.profile, candidate, s_exec.segment_index, err_msg, sizeof(err_msg))) {
        kind = PROFILE_LIVE_PICKUP_POLL_CHECKED;
        result = PROFILE_LIVE_PICKUP_REFUSED_WINDOW;
    } else {
        kind = PROFILE_LIVE_PICKUP_POLL_CHECKED;
        result = PROFILE_LIVE_PICKUP_OK;

        /* MEDIUM (review, 2026-09-19): io_seg_runtime_t.remaining_s is
         * seeded ONCE from the OLD profile's dwell_min at io_seg_start() and
         * only ever counted down from there (io_segs_tick()) -- swapping
         * s_exec.profile's content below does nothing to it, so an adopted
         * dwell_min change on a currently-active NON-BLOCKING relay/IO
         * segment was logged as adopted but silently had no effect on that
         * segment's own countdown. Re-derive it here, under this same lock,
         * against the OLD profile still in s_exec.profile (about to be
         * overwritten) so the amount of time already spent in the segment is
         * computed from the dwell it was actually started with, then applied
         * to the NEW dwell -- pure arithmetic, no I/O, no other io_seg_
         * runtime_t field touched (segment_index/dwelling/every firing-stats
         * accumulator keep the same continuity guarantee as the profile
         * swap itself). A BLOCKING relay/IO segment doesn't need this: it is
         * still the CURRENT schedule segment, so its own dwell is read fresh
         * out of s_exec.profile.segments[segment_index] by the ordinary
         * segment-stepping path once the swap below lands -- there is no
         * separate stale copy of its dwell anywhere.
         *
         * Pass-3 review fix (2026-09-19): this loop reads BOTH
         * s_exec.profile.segments[i] (the OLD profile, for elapsed_s) and
         * candidate->segments[i] (the NEW one, for new_dwell_s), so it must
         * be bounded by the SMALLER of the two segment_counts, not just the
         * old one -- a live edit that shortens the profile (legal per
         * live_edit_check_window(), segment_count may drop to
         * segment_index + 1) could otherwise index candidate->segments[]
         * past its own segment_count. An active IO segment at an index the
         * new profile no longer has is left to the ordinary end-of-segment
         * path once the swap lands, same as it already handles any segment
         * beyond the new segment_count today. Bound and per-segment
         * arithmetic are both pulled out to profile_executor_live_pickup.c
         * so they are host-testable on their own (that pure module's own
         * test executable can drive a shortened-profile case directly). */
        uint8_t seg_n = profile_live_pickup_io_seg_rederive_count(s_exec.profile.segment_count,
                                                                   candidate->segment_count, PROFILE_MAX_SEGMENTS);
        for (uint8_t i = 0; i < seg_n; i++) {
            io_seg_runtime_t *r = &s_exec.io_segs[i];
            if ((!r->active && !r->resume_pending) || r->blocking) {
                continue;
            }
            r->remaining_s = profile_live_pickup_rederive_remaining_s(s_exec.profile.segments[i].dwell_min,
                                                                       r->remaining_s,
                                                                       candidate->segments[i].dwell_min);
        }

        /* Swap CONTENT only -- segment_index/segment_elapsed_s/dwelling/
         * io_segs/every firing-stats accumulator are left exactly as they
         * were, which is the continuity guarantee plan section 1 asks for
         * ("the running segment keeps running"). Race-free against a
         * concurrent segment advance: both the window check just above and
         * this swap run under the SAME lock acquisition, against the SAME
         * s_exec.segment_index read, so nothing can move between the two. */
        /* CL-01: a changed target_c on the dwelling segment must ramp, not
         * step. Compare OLD content (still in s_exec.profile) to the new. */
        bool clear_dwell = false;
        if (s_exec.segment_index < s_exec.profile.segment_count && s_exec.segment_index < candidate->segment_count) {
            clear_dwell = profile_live_pickup_dwell_target_changed(
                s_exec.dwelling, s_exec.profile.segments[s_exec.segment_index].target_c,
                candidate->segments[s_exec.segment_index].target_c);
        }
        if (profile_live_pickup_plan_changed(&s_exec.profile, candidate)) {
            s_exec.lb_verdict_mask = 0; /* LEADBACK round 3: a remembered verdict was about the old plan; the latch stays (one deferral per run) */
            s_exec.pk_defer = false; /* G4SAG-R1: the knife deferral's peak belonged to the old plan; the rule judges again at the next trip */
            for (uint8_t lz = 0; lz < MAX31856_CHANNEL_COUNT; lz++) s_exec.lb_f_prev[lz] = -1.0; /* L4: the last hourly heat-work sample was about the old plan: the next hourly rate must not mix two plans */
            s_exec.lb_need_s = 0.0f;
            stallend_reset(&s_exec.stall_end); /* STALLEND: the stored heat work belongs to the old plan and firing cone; the 3 h window starts again on an edited plan */
        }
        s_exec.profile = *candidate;
        if (clear_dwell) {
            s_exec.dwelling = false;
            s_exec.hold_clock_started = false;
            s_exec.hh_arrived = false;
            s_exec.hh_wall_s = 0.0f;
            s_exec.dwell_arrived_hot = false;
            s_exec.segment_elapsed_s = 0;
            s_exec.segment_elapsed_rem_ms = 0;
            s_exec.dwell_credit_applied_s = 0.0f;
            s_exec.dwell_credit_cap_s = 0.0f;
            ESP_LOGW(PE_TAG, "live edit changed dwelling segment %u target: dwell cleared, ramping to new target",
                     s_exec.segment_index);
        }
    }

    /* HIGH-1: only a CHECKED outcome (OK or a REFUSED_*) may consume this
     * generation -- see profile_live_pickup_should_advance_generation()'s
     * doc comment. */
    if (profile_live_pickup_should_advance_generation(kind, result)) {
        s_exec.live_edit_generation = gen;
    }

    if (kind == PROFILE_LIVE_PICKUP_POLL_CHECKED) {
        if (result == PROFILE_LIVE_PICKUP_OK) {
            ESP_LOGW(PE_TAG, "OPERATOR ACTION MID-FIRING: live profile edit adopted at segment %u",
                     s_exec.segment_index);
            s_exec.live_edit_last_refusal.valid = false;
        } else {
            /* MEDIUM-3 (review): recorded, not just logged, so pass 2's
             * planned GET /api/profile/live has something to read. */
            s_exec.live_edit_last_refusal.valid = true;
            s_exec.live_edit_last_refusal.generation = gen;
            s_exec.live_edit_last_refusal.result = result;
            snprintf(s_exec.live_edit_last_refusal.err_msg, sizeof(s_exec.live_edit_last_refusal.err_msg), "%s",
                     err_msg);
            unit_text_render_inplace(err_msg, sizeof(err_msg), false); /* the log is a machine exit: plain Celsius, no marker (the stored copy keeps it for the LCD) */
            ESP_LOGW(PE_TAG, "live profile edit NOT adopted (result %d): %s", (int)result, err_msg);
        }
    }
    xSemaphoreGive(s_exec.lock);
    free(candidate);
}

/* profile_resolve_on_off_rule() -- see profile_executor_internal.h for the
 * full contract. Pure lookup: linear scan of at most PROFILE_MAX_ON_OFF_RULES
 * entries, no side effects. */
on_off_trigger_rule_t profile_resolve_on_off_rule(const profile_t *p, uint8_t zone_index, uint8_t segment_index)
{
    on_off_trigger_rule_t resolved = {
        .enable = false,
        .phase_mask = 0,
        .direction_mask = 0,
        .temp_cmp = ON_OFF_TEMP_CMP_NONE,
        .temp_threshold_c = 0.0f,
        .time_start_s = 0,
        .time_stop_s = 0,
        .invert = false,
    };
    if (!p) {
        return resolved;
    }
    for (uint8_t ri = 0; ri < p->on_off_rule_count && ri < PROFILE_MAX_ON_OFF_RULES; ri++) {
        const profile_on_off_rule_t *pr = &p->on_off_rules[ri];
        if (!pr->enable || pr->zone_index != zone_index || pr->segment_index != segment_index) {
            continue;
        }
        resolved.enable = true;
        resolved.phase_mask = pr->phase_mask;
        resolved.direction_mask = pr->direction_mask;
        resolved.temp_cmp = (pr->temp_source == 1) ? (on_off_temp_cmp_t)pr->temp_cmp : ON_OFF_TEMP_CMP_NONE;
        resolved.temp_threshold_c = pr->temp_threshold_c;
        resolved.time_start_s = pr->time_start_s;
        resolved.time_stop_s = pr->time_stop_s;
        resolved.invert = pr->invert;
        break; /* validate_on_off_rules() (profiles_http.c) enforces at most one stored rule
                * per (segment, zone) pair -- first match is the only one */
    }
    return resolved;
}

/* HP-02 observability: accumulate the seconds a zone has spent asking for
 * (near) full heat while its relay was NOT commanded on, resetting the moment
 * the two agree again. Called once per active zone per tick, after this
 * tick's apply_relay() has settled relay_commanded_on. A few seconds here is
 * normal PWM timing (first window, min-off hold); minutes is the bench's
 * "duty 1.00, relay off, nothing else set" signature. */
static void profile_executor_account_relay_starvation(zone_runtime_t *z, float dt_s)
{
    if (z->duty >= PROFILE_EXECUTOR_RELAY_STARVED_DUTY && !z->relay_commanded_on) {
        z->relay_starved_s += dt_s;
    } else {
        z->relay_starved_s = 0.0f;
    }
}

/* ---- control task ----------------------------------------------------------- */

/* Not inlined into executor_task_entry(): its frame is at the stack budget ceiling (check_executor_task_stack_budget). */
#if defined(__GNUC__)
static __attribute__((noinline)) void exec_tick_account(uint32_t dt_ms, float dt_s)
#else
static void exec_tick_account(uint32_t dt_ms, float dt_s)
#endif
{
    exec_elapsed_accumulate(&s_exec.total_elapsed_s, &s_exec.total_elapsed_rem_ms, dt_s);
    runk_add(&s_runk, exec_run_kind(), dt_ms);
}


/* Heat-work estimate after the run left RUNNING (done/faulted/aborted/paused): keep integrating the natural
 * cool until each zone is HEATWORK_COOL_STOP_BELOW_PEAK_C under its own peak (heatwork_estimator.h), then
 * stop (hw_live = false). PAUSED is still a live run, so it keeps run_active = true. Caller holds s_exec.lock
 * and passes the snapshot read BEFORE the lock (no producer call here). Observation only: no relay effect. */
static void heatwork_cooling_tick(TickType_t now, const ThermoChannelSnapshot *snap)
{
    uint32_t dt_ms = ticks_to_ms(now - s_exec.hw_prev_tick);
    s_exec.hw_prev_tick = now;
    if (dt_ms == 0) dt_ms = PROFILE_EXECUTOR_TICK_MS;
    if (dt_ms > 10000u) dt_ms = 10000u; /* a long stall must not credit minutes at one reading */
    const float dt_s = (float)dt_ms / 1000.0f;
    const bool run_active = (s_exec.state == PROFILE_EXEC_PAUSED);
    bool any_live = false;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        zone_runtime_t *zr = &s_exec.zones[zi];
        if (!zr->active || zr->hw.frozen) continue;
        uint8_t tmask = 0;
        zones_config_get_thermo_mask(zi, &tmask);
        bool valid = false;
        float combined = thermo_combine(snap->raw_c, snap->ok, THERMO_SNAPSHOT_CHANNELS, tmask, &valid);
        float cal_c = valid ? zones_config_apply_cal(zi, combined) : NAN;
        heatwork_accumulate(&zr->hw, cal_c, valid, dt_s, run_active);
        if (!zr->hw.frozen) any_live = true;
    }
    if (!any_live) s_exec.hw_live = false;
}

#define EXEC_RESUME_AT_LIMIT_FALL_C 60.0f /* PAUSELIM: a kiln that was lock-held at its limit and lost less than this keeps its setpoint at the resume */
#define EXEC_RESUME_SPREAD_C 50.0f /* PAUSEFIX: the most the restart setpoint may sit under the hottest driven zone (the Pico flags a zone more than 75 C over the setpoint) */
#define EXEC_RESUME_FALLBACK_RATE_C_PER_HR 100.0f /* PAUSEFIX M3: the climb back of a hold that stores no ramp rate, when no driving zone stores a maximum ramp either (no such named constant existed) */
/* PAUSEFIX H1: a thermocouple that slips during the pause. The executor samples every second while paused (the shared read of the tick), so the test keeps an older reading as the reference
 * until it is about EXEC_PF_REF_S old and tests EVERY sample against it: a driving zone whose valid reading is under the reference by more than a cooling kiln and the thermocouple's own switching
 * step explain (EXEC_PF_FALL_C + EXEC_PF_FALL_C_PER_MIN x the age of the reference; a reference over EXEC_PF_DT_CAP_S old is not judged) is marked "fell in the pause". Slips slower than about
 * 24 to 36 C a minute are not seen (they hide behind the allowance). The mark clears when the reading is back up from its low by half of the fall (first fall, grown over EXEC_PF_GROW_S), and in the
 * pause with the heat off by EXEC_PF_RISE_C at most: a closed kiln's reading comes back from a lid opening, a slipped thermocouple keeps falling. When every driving zone with a valid reading fell within
 * EXEC_PF_LID_S of the others (two or more zones) it is real cooling and the marks are ignored. A marked zone gets no step back; the other zones step back to the coldest unmarked one. */
#define EXEC_PF_FALL_C 16.0f
#define EXEC_PF_FALL_C_PER_MIN 12.0f
#define EXEC_PF_DT_CAP_S 180.0f
#define EXEC_PF_REF_MS 30000u
#define EXEC_PF_GROW_MS 60000u
#define EXEC_PF_LID_MS 60000u
#define EXEC_PF_RISE_C 10.0f
#define EXEC_PF_UP_MS 30000u /* a rise clears a mark only after the reading has stayed up this long without a break (a loose contact's one-second spike does not) */
#define EXEC_PF_COMMON_MS 2000u /* all driving zones fell within this of each other: a common electrical drop, not a lid (sheathed thermocouples in an opened kiln never fall together that fast) */
#define EXEC_PF_COOL_GATE_C 5.0f /* while running the fall test only judges a zone whose reading is not above the setpoint by more than this (a cooling segment is a fall by design) */
#define EXEC_PF_WAIT_MS 60000u /* the step stays pending this long after the resume while a zone is marked (a dip across the resume tick recovers) */
/* Plain statics (.bss, zero at boot): the executor task, s_exec.lock held. A start clears everything; a pause restarts the references and keeps the marks. */
static float s_pf_r0_c[MAX31856_CHANNEL_COUNT], s_pf_r1_c[MAX31856_CHANNEL_COUNT], s_pf_pre_c[MAX31856_CHANNEL_COUNT], s_pf_low_c[MAX31856_CHANNEL_COUNT], s_pf_fall_c[MAX31856_CHANNEL_COUNT], s_pf_off_c[MAX31856_CHANNEL_COUNT];
static uint32_t s_pf_r0_ms[MAX31856_CHANNEL_COUNT], s_pf_r1_ms[MAX31856_CHANNEL_COUNT], s_pf_mark_ms[MAX31856_CHANNEL_COUNT], s_pf_wait_ms;
static bool s_pf_wait_on;
static uint8_t s_pf_fell;          /* bit per zone: fell in the pause (or while running: kept over a pause until a start or a sustained rise) */
static uint8_t s_pf_up;            /* bit per zone: the reading is up from its low by the clearing amount since s_pf_up_ms */
static uint32_t s_pf_up_ms[MAX31856_CHANNEL_COUNT];
static float s_resume_goal_c;      /* the setpoint before the resume step (a blocking relay/IO segment climbs back to it) */
static uint8_t s_resume_climb_seg; /* the segment the climb belongs to */

static bool s_pause_lock_held; /* PAUSELIM: the ramp lock was held when the pause began */
static float s_pause_ref_c[MAX31856_CHANNEL_COUNT]; /* PAUSELIM: each zone's reading when the pause began (NaN: none) */
static float s_pause_integral[MAX31856_CHANNEL_COUNT]; /* PAUSELIM: the PID integral when the pause began */
static float s_pause_seg_c; /* PAUSELIM: the setpoint when the pause began: a lower segment target afterwards (a jump down, a live edit) needs less heat than the kept integral */
static uint8_t s_pause_keep_mask; /* PAUSELIM: zones that still wait for their integral after a resume */
#if defined(__GNUC__)
#define EXEC_KEEP_NOINLINE __attribute__((noinline)) /* off the executor task entry's frame (stack budget) */
#else
#define EXEC_KEEP_NOINLINE
#endif
static bool s_pause_at_rail; /* PAUSELIM: a driving zone was at full duty when the pause began: the kiln has no reserve */
float exec_pause_ref_c(uint8_t zi) { return zi < MAX31856_CHANNEL_COUNT ? s_pause_ref_c[zi] : NAN; }

void exec_pausefix_reset(bool at_pause)
{
    const uint32_t now_ms = ticks_to_ms(xTaskGetTickCount());
    if (!at_pause) { s_pf_fell = 0u; s_pf_up = 0u; } /* only a start clears the marks (besides the rise rules): a second pause remembers the slip of the first */
    s_pf_wait_on = false;
    bool keep_first = false; /* PAUSELIM: a second pause while a zone's post-pause allowance is still live keeps the first reference (the kiln has not recovered yet), so repeated pauses cannot add up to more than the limit */
    if (at_pause) {
        for (uint8_t kz = 0; kz < MAX31856_CHANNEL_COUNT; kz++) {
            const thermal_guard_state_t *kg = &s_exec.zones[kz].guard_state;
            if (s_exec.zones[kz].active && kg->g4r_left_s > 0.0f && isfinite(kg->g4r_ref_c) && s_exec.zones[kz].actual_cal_c < kg->g4r_ref_c - 3.0f) keep_first = true; /* really not recovered yet */
        }
        s_pause_lock_held = s_exec.ramp_lock_held;
        bool was_rail = false; /* a pause while the last one is still being recovered: the guard's own at-rail state is new, the answer of the first pause stands */
        for (uint8_t kz = 0; kz < MAX31856_CHANNEL_COUNT; kz++) if (s_pause_at_rail && s_exec.zones[kz].active && s_exec.zones[kz].guard_state.g4r_left_s > 0.0f) was_rail = true;
        s_pause_at_rail = was_rail;
        if (s_pause_keep_mask == 0u) s_pause_seg_c = s_exec.target_c;
        for (uint8_t kz = 0; kz < MAX31856_CHANNEL_COUNT; kz++) {
            const zone_runtime_t *kr = &s_exec.zones[kz];
            if ((s_pause_keep_mask & (1u << kz)) == 0u && !(was_rail && s_exec.resume_step)) s_pause_integral[kz] = kr->pid_state.integral; /* a zone still waiting for its integral from the last pause keeps that one */
            if (kr->active && !kr->faulted && !kr->rt_active && profile_executor_zone_drives_run(kz) && (kr->guard_state.drift_in_band ? kr->guard_state.g4b_prev_rail : kr->guard_state.g4f_rail_s > 0.0f)) s_pause_at_rail = true;
        }
    }
    s_pause_keep_mask = 0u;
    if (!(at_pause && s_exec.resume_climb)) s_resume_goal_c = 0.0f; /* a pause during the climb back keeps the goal the first pause stepped away from */
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi];
        const uint8_t bit = (uint8_t)(1u << zi);
        const bool have = at_pause && z->active && z->actual_valid && isfinite(z->actual_cal_c);
        s_pf_r0_c[zi] = have ? z->actual_cal_c : NAN; /* the last valid reading before the pause */
        s_pause_ref_c[zi] = have ? ((keep_first && z->guard_state.g4r_left_s > 0.0f && isfinite(z->guard_state.g4r_ref_c) && z->actual_cal_c < z->guard_state.g4r_ref_c) ? z->guard_state.g4r_ref_c : z->actual_cal_c) : NAN;
        s_pf_r1_c[zi] = NAN;
        s_pf_r0_ms[zi] = s_pf_r1_ms[zi] = now_ms;
        s_pf_off_c[zi] = NAN;
        if (at_pause && (s_pf_fell & bit) != 0u) { /* a marked zone keeps its mark; its low is the reading now (the rise is judged from there), the first fall is what it is from that low */
            if (have) {
                s_pf_low_c[zi] = z->actual_cal_c;
                s_pf_fall_c[zi] = fmaxf(s_pf_pre_c[zi] - z->actual_cal_c, 2.0f);
            }
            s_pf_up = (uint8_t)(s_pf_up & ~bit);
            continue; /* pre, mark time kept */
        }
        s_pf_pre_c[zi] = s_pf_low_c[zi] = s_pf_fall_c[zi] = NAN;
        s_pf_mark_ms[zi] = now_ms;
    }
}

/* One valid reading (calibrated) of a driving zone, now: fall test against the reference, mark / clear. paused: the heat is off (the pause), else the first ticks after the resume. */
static void exec_pf_check(uint8_t zi, float cal_c, uint32_t now_ms, bool paused)
{
    const uint8_t bit = (uint8_t)(1u << zi);
    if (!isfinite(cal_c)) return;
    const float off_c = zones_config_apply_cal(zi, 0.0f);
    if (isfinite(s_pf_off_c[zi]) && fabsf(off_c - s_pf_off_c[zi]) > 0.01f) { /* the user changed the offset: every reading after it is on another scale, start over */
        s_pf_r0_c[zi] = s_pf_r1_c[zi] = NAN;
        s_pf_fell = (uint8_t)(s_pf_fell & ~bit);
        s_pf_up = (uint8_t)(s_pf_up & ~bit);
    }
    s_pf_off_c[zi] = off_c;
    if ((s_pf_fell & bit) != 0u) {
        if (cal_c < s_pf_low_c[zi]) {
            s_pf_low_c[zi] = cal_c;
            s_pf_up = (uint8_t)(s_pf_up & ~bit);
        } else {
            const float fall = s_pf_fall_c[zi];
            const float need = paused ? fminf(EXEC_PF_RISE_C, 0.5f * fall) : 0.5f * fall;
            if (cal_c >= s_pf_low_c[zi] + need) { /* back up from the low: it clears the mark only when it stays up for EXEC_PF_UP_MS without a break */
                if ((s_pf_up & bit) == 0u) { s_pf_up = (uint8_t)(s_pf_up | bit); s_pf_up_ms[zi] = now_ms; }
                else if ((uint32_t)(now_ms - s_pf_up_ms[zi]) >= EXEC_PF_UP_MS) { s_pf_fell = (uint8_t)(s_pf_fell & ~bit); s_pf_up = (uint8_t)(s_pf_up & ~bit); }
            } else {
                s_pf_up = (uint8_t)(s_pf_up & ~bit);
            }
        }
        if ((s_pf_fell & bit) != 0u && (uint32_t)(now_ms - s_pf_mark_ms[zi]) <= EXEC_PF_GROW_MS) s_pf_fall_c[zi] = s_pf_pre_c[zi] - s_pf_low_c[zi]; /* the first fall grows while the slip is still falling; after that it is fixed (natural cooling does not raise the bar) */
    } else {
        if (isfinite(s_pf_r1_c[zi]) && (float)(now_ms - s_pf_r1_ms[zi]) / 1000.0f > EXEC_PF_DT_CAP_S) s_pf_r0_c[zi] = s_pf_r1_c[zi] = NAN; /* no sample for a long time: nothing to judge against */
        const bool use0 = isfinite(s_pf_r0_c[zi]) && (float)(now_ms - s_pf_r0_ms[zi]) / 1000.0f <= EXEC_PF_DT_CAP_S;
        const float ref = use0 ? s_pf_r0_c[zi] : s_pf_r1_c[zi];
        const uint32_t ref_ms = use0 ? s_pf_r0_ms[zi] : s_pf_r1_ms[zi];
        if (isfinite(ref)) {
            const float age_s = (float)(now_ms - ref_ms) / 1000.0f;
            if (ref - cal_c > EXEC_PF_FALL_C + EXEC_PF_FALL_C_PER_MIN * age_s / 60.0f) {
                s_pf_fell = (uint8_t)(s_pf_fell | bit);
                s_pf_pre_c[zi] = ref;
                s_pf_low_c[zi] = cal_c;
                s_pf_fall_c[zi] = ref - cal_c;
                s_pf_mark_ms[zi] = now_ms;
                s_pf_up = (uint8_t)(s_pf_up & ~bit);
            }
        }
    }
    if (!isfinite(s_pf_r1_c[zi]) || (uint32_t)(now_ms - s_pf_r1_ms[zi]) >= EXEC_PF_REF_MS) { /* the reference ages: the reading ~30 s ago becomes it, this one the next */
        if (isfinite(s_pf_r1_c[zi])) { s_pf_r0_c[zi] = s_pf_r1_c[zi]; s_pf_r0_ms[zi] = s_pf_r1_ms[zi]; }
        s_pf_r1_c[zi] = cal_c;
        s_pf_r1_ms[zi] = now_ms;
    }
}

/* PAUSEFIX r3: the same fall test on every running tick, so a slip that came shortly before a pause is known at the pause. A mark made here changes nothing while running (no notice, no fault, no control
 * change); it only decides, at a later resume, that the zone gets no step back, and it clears by the same rise rules. A zone whose reading sits above the setpoint (a cooling segment, a
 * relay/IO off period) is not judged and loses its reference: a fall by design is no slip. Lock held. */
static void exec_pf_running(const bool *sensor_ok)
{
    const uint32_t now_ms = ticks_to_ms(xTaskGetTickCount());
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi];
        if (!z->active || z->faulted || !sensor_ok[zi] || z->rt_active || !isfinite(z->actual_c) || !isfinite(z->actual_cal_c) || !profile_executor_zone_drives_run(zi)) continue;
        if (s_exec.at_run || !(s_exec.target_c >= z->actual_cal_c - EXEC_PF_COOL_GATE_C)) {
            s_pf_r0_c[zi] = s_pf_r1_c[zi] = NAN;
            s_pf_fell = (uint8_t)(s_pf_fell & ~(1u << zi));
            s_pf_up = (uint8_t)(s_pf_up & ~(1u << zi));
            continue;
        }
        exec_pf_check(zi, z->actual_cal_c, now_ms, false);
    }
}

/* The paused shared sample (executor task, lock held, state PAUSED, snap = this tick's own read). */
static void exec_pf_sample(const ThermoChannelSnapshot *snap)
{
    const uint32_t now_ms = ticks_to_ms(xTaskGetTickCount());
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi];
        if (!z->active || z->faulted || z->rt_active || !profile_executor_zone_drives_run(zi)) continue;
        uint8_t tmask = 0;
        zones_config_get_thermo_mask(zi, &tmask);
        bool valid = false;
        const float combined = thermo_combine(snap->raw_c, snap->ok, THERMO_SNAPSHOT_CHANNELS, tmask, &valid);
        if (valid) exec_pf_check(zi, zones_config_apply_cal(zi, combined), now_ms, true);
    }
}

/* PAUSEFIX: the segment before the current relay/IO one heated (its target at or above where it started): only then the kiln was holding heat and the setpoint climbs back after a pause. */
static bool exec_io_holds_heat(float *rate_c_per_hr)
{
    int j = (int)s_exec.segment_index - 1;
    while (j >= 0 && s_exec.profile.segments[j].seg_kind == PROFILE_SEG_KIND_RELAY_IO) j--;
    if (j < 0) return false;
    int k = j - 1;
    while (k >= 0 && s_exec.profile.segments[k].seg_kind == PROFILE_SEG_KIND_RELAY_IO) k--;
    const float start_c = k >= 0 ? s_exec.profile.segments[k].target_c : 0.0f;
    *rate_c_per_hr = s_exec.profile.segments[j].ramp_c_per_hr;
    return s_exec.profile.segments[j].target_c >= start_c;
}

/* The rate a climb back runs at: the segment's own, else the lowest stored maximum ramp of the driving zones, else the named constant. */
float exec_resume_climb_rate_c_per_hr(float seg_rate_c_per_hr)
{
    if (seg_rate_c_per_hr > 0.0f) return seg_rate_c_per_hr;
    float low = 0.0f;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi];
        float mr = 0.0f;
        if (!z->active || !profile_executor_zone_drives_run(zi) || !zones_config_get_max_ramp(zi, &mr) || !isfinite(mr) || !(mr > 0.0f)) continue;
        if (low <= 0.0f || mr < low) low = mr;
    }
    return low > 0.0f ? low : EXEC_RESUME_FALLBACK_RATE_C_PER_HR;
}

/* PAUSEFIX: the first tick after a resume. The pause cooled the kiln while the shared setpoint stayed where it was; when the ramp lock would hold (some driven zone is colder than the
 * setpoint by more than its band) the setpoint steps back to the coldest driven zone with a valid reading (its lock-equivalent target, so a trim counts), never up. A ramp then continues
 * from there at its own rate (the lock keeps it from outrunning a zone); a hold climbs back at the segment's ramp rate (resume_climb; its fallback when it has none) and its timer waits meanwhile,
 * as does a blocking relay/IO segment that was holding heat (back to the setpoint it had). Zones that are still within their band change nothing. A zone that fell in the pause (H1) is left out of
 * all of it; a released weak zone, a ride-through or follow zone (rt_active) pulls nothing down. Returns false when no driving zone had a valid reading (the step stays pending).
 * Caller holds s_exec.lock and has this tick's readings in zones[].actual_c / sensor_ok. */
static bool exec_resume_step_back(const bool *sensor_ok)
{
    float cold_c = NAN, hot_c = NAN;
    uint8_t cold_zi = 0xFFu;
    bool lagging = false, any_valid = false;
    const uint32_t now_ms = ticks_to_ms(xTaskGetTickCount());
    uint8_t n_drv = 0u, n_fell = 0u;
    uint32_t mark_min = 0xFFFFFFFFu, mark_max = 0u;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) { /* pass 1: the fall test of every driving zone with a valid reading, then the lid rule */
        const zone_runtime_t *z = &s_exec.zones[zi];
        if (!z->active || z->faulted || !sensor_ok[zi] || z->rt_active || !isfinite(z->actual_c) || !profile_executor_zone_drives_run(zi)) continue;
        exec_pf_check(zi, z->actual_cal_c, now_ms, false);
        n_drv++;
        if ((s_pf_fell & (1u << zi)) != 0u) {
            n_fell++;
            if (s_pf_mark_ms[zi] < mark_min) mark_min = s_pf_mark_ms[zi];
            if (s_pf_mark_ms[zi] > mark_max) mark_max = s_pf_mark_ms[zi];
        }
    }
    if (n_drv >= 2u && n_fell == n_drv) { /* every driving zone with a valid reading fell (a driving zone without one: its fall is unknown, the rest are not a lid by themselves, n_drv counts valid zones only) */
        const uint32_t spread = (uint32_t)(mark_max - mark_min);
        if (spread > EXEC_PF_COMMON_MS && spread <= EXEC_PF_LID_MS) { /* within 2 to 60 s of each other: the lid, real cooling, not a slipped thermocouple: the marks are ignored (the notice says so) */
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) if ((s_pf_fell & (1u << zi)) != 0u) tcstep_mark_pause_fall(zi, s_pf_pre_c[zi] - s_pf_low_c[zi]);
            s_pf_fell = 0u;
            s_pf_up = 0u;
        } /* within 2 s: a common electrical drop, the marks are kept (no step back, guard 4 as before the package; the notice comes with the wait) */
    }
    if (!s_pf_wait_on) { s_pf_wait_on = true; s_pf_wait_ms = now_ms; }
    const bool wait_over = (uint32_t)(now_ms - s_pf_wait_ms) >= EXEC_PF_WAIT_MS;
    bool marked = false;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi];
        if (!z->active || z->faulted || !sensor_ok[zi] || z->rt_active || !isfinite(z->actual_c)) continue;
        if (!profile_executor_zone_drives_run(zi)) { /* L2: a monitor-only zone's valid reading counts for the hottest-reading limit only (the Pico's S2 counts it) */
            if (z->monitor_only && (!isfinite(hot_c) || z->actual_c > hot_c)) hot_c = z->actual_c;
            continue;
        }
        any_valid = true;
        if ((s_pf_fell & (1u << zi)) != 0u) { /* fell in the pause: no step back for it; the existing reading-step notice says so once the wait is over */
            marked = true;
            if (wait_over) tcstep_mark_pause_fall(zi, s_pf_pre_c[zi] - s_pf_low_c[zi]);
            continue;
        }
        const float eq_c = z->actual_c - fminf(z->trim_applied_c, 0.0f);
        if (!isfinite(hot_c) || eq_c > hot_c) hot_c = eq_c;
        if (weak_release_zone_released(&s_exec, zi)) continue; /* M1: a released weak zone is far below on purpose */
        if (!isfinite(cold_c) || eq_c < cold_c) { cold_c = eq_c; cold_zi = zi; }
        if (s_exec.target_c - eq_c > EXEC_RAMP_LOCK_BAND_C(zi)) lagging = true;
    }
    if (!any_valid) return false;
    const bool done = !marked || wait_over; /* a marked zone keeps the step pending for EXEC_PF_WAIT_MS: a dip across the resume tick recovers and the zone then counts */
    /* A reading far below its peers (a thermocouple pulled out of the kiln, a dead element that cooled more) must not drag the shared setpoint to it: the others would sit far above it (the Pico's over-setpoint check)
     * and the fault would only be caught at the old time. The restart is never more than EXEC_RESUME_SPREAD_C under the hottest driven zone; a zone left outside its band then holds the lock and guard 4 as before. */
    cold_c = fmaxf(cold_c, hot_c - EXEC_RESUME_SPREAD_C);
    if (!lagging || !isfinite(cold_c) || !(cold_c < s_exec.target_c)) return done;
    /* PAUSELIM: a kiln that was at its limit under a held ramp lock and lost less than EXEC_RESUME_AT_LIMIT_FALL_C resumes at the setpoint it had: stepping to its reading put the hotter zones above the setpoint (no heat for about 3 minutes) and let the setpoint run away from a kiln that cannot follow. */
    if (s_pause_lock_held && cold_zi < MAX31856_CHANNEL_COUNT) {
        const float ref_c = s_pause_ref_c[cold_zi]; /* the reading when the pause began. Never s_pf_r0_c: that one rolls, it is 30 to 60 s old, so any slow cooling (every long pause) would pass this test */
        if (isfinite(ref_c) && ref_c - s_exec.zones[cold_zi].actual_cal_c < EXEC_RESUME_AT_LIMIT_FALL_C) return done; /* the ramp lock held at this pause IS the lag; the reference may be the first pause's (higher) reading, so it is not compared with the setpoint */
    }

    const profile_segment_t *seg = exec_eff_seg();
    bool climb = s_exec.dwelling;
    if (!climb && seg != NULL && seg->seg_kind == PROFILE_SEG_KIND_RELAY_IO && seg->io_blocking) {
        float r = 0.0f;
        climb = exec_io_holds_heat(&r);
    }
    /* a climb already running (a second pause during it) keeps the goal it had: the goal never goes down in the step */
    s_resume_goal_c = (s_exec.resume_climb && s_resume_goal_c > 0.0f) ? fmaxf(s_resume_goal_c, s_exec.target_c) : s_exec.target_c;
    s_exec.target_c = cold_c;
    s_exec.target_rate_c_per_s = 0.0f;
    s_exec.resume_climb = s_exec.resume_climb || climb;
    s_resume_climb_seg = (uint8_t)s_exec.segment_index;
    return done;
}

/* PAUSELIM: a kiln at its limit keeps its PID integral over a pause: the resume's bumpless seed (and pid.c outside pid_range_c) sets it to 0, which drops a zone that ran just under
 * full duty to about half of it for hours, and a kiln with no reserve then sags or stalls (guard 1 or 4, or finished short). Each zone gets it back when its reading is inside its PID range again, until it is 5 C inside.
 * On a kiln with reserve the seed stands. Every tick after a resume until each zone had it; lock held, readings fresh. */
static void EXEC_KEEP_NOINLINE exec_resume_keep_integral(void)
{
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        zone_runtime_t *z = &s_exec.zones[zi];
        const uint8_t bit = (uint8_t)(1u << zi);
        if ((s_pause_keep_mask & bit) == 0u) continue;
        if (!z->active || z->faulted || z->rt_active || !(z->control_mode == ZONE_CONTROL_MODE_PID || z->control_mode == ZONE_CONTROL_MODE_PID_FUZZY) || !isfinite(s_pause_integral[zi])) { s_pause_keep_mask = (uint8_t)(s_pause_keep_mask & ~bit); continue; }
        if (!z->actual_valid || !(fabsf(zone_commanded_setpoint_c(z, zi) - z->actual_c) < z->pid_cfg.pid_range_c)) continue;
        if (!(s_exec.segment_index < s_exec.profile.segment_count) || s_exec.profile.segments[s_exec.segment_index].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP ||
            !(s_exec.profile.segments[s_exec.segment_index].target_c < s_pause_seg_c - z->pid_cfg.pid_range_c)) {
            z->pid_state.integral = fmaxf(z->pid_state.integral, s_pause_integral[zi]);
        }
        if (fabsf(zone_commanded_setpoint_c(z, zi) - z->actual_c) < z->pid_cfg.pid_range_c - 5.0f) s_pause_keep_mask = (uint8_t)(s_pause_keep_mask & ~bit); /* at the edge of the range pid.c clears it again on each way out, the zone hovers there: done only 5 C inside */
    }
}

/* COOLING: a once-a-second observer, registered at boot (NULL in host tests, which link no cooling code). */
static profile_executor_tick_due_fn s_exec_tick_due;
static profile_executor_tick_feed_fn s_exec_tick_feed;
void profile_executor_set_tick_hook(profile_executor_tick_due_fn due, profile_executor_tick_feed_fn feed)
{
    s_exec_tick_due = due;
    s_exec_tick_feed = feed;
}

/* Out of line: executor_task_entry()'s frame is at the stack budget ceiling (check_executor_task_stack_budget). */
#if defined(__GNUC__)
#define EXEC_NOINLINE __attribute__((noinline))
#else
#define EXEC_NOINLINE
#endif
static bool s_exec_tick_read; /* this tick read the bus */
/* The pre-lock bus read of one tick: the control tick needs it (control_needs_it), or the cooling service asked for it (idle, once a minute). Kept out of
 * executor_task_entry() so its frame stays small; the read itself stays in the entry (source-order tests pin it there). */
static EXEC_NOINLINE bool exec_tick_read(bool control_needs_it)
{
    s_exec_tick_read = control_needs_it || (s_exec_tick_due != NULL && s_exec_tick_due());
    return s_exec_tick_read;
}
/* The cooling estimate feeds from THIS tick's own reading, never a second bus read (two reads in a tick can pass guard 9's 10 s); outside s_exec.lock
 * (the feed takes the lock itself, briefly). */
static EXEC_NOINLINE void exec_cooling_feed(const ThermoChannelSnapshot *snap)
{
    if (s_exec_tick_feed != NULL) s_exec_tick_feed(s_exec_tick_read ? snap : NULL);
}

/* STACK32: out of line so the safety_link_status_t scratch is not in executor_task_entry()'s frame (check_executor_task_stack_budget).
 * True when a fresh Pico status says TRIPPED; false with no link object or a failed read, as the inline reads were. */
static EXEC_NOINLINE bool exec_sample_pico_tripped(void)
{
    safety_link_status_t st;
    return s_exec.safety && safety_link_get_status(s_exec.safety, &st) == ESP_OK && relay_authority_pico_tripped(&st);
}

static EXEC_NOINLINE void exec_not_running_tick_tail(bool pre_lock_pico_tripped); /* defined below the entry */

void executor_task_entry(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(PROFILE_EXECUTOR_TICK_MS));

        /* HIGH-2 (review): called OUTSIDE s_exec.lock -- it takes the lock
         * itself, briefly, at need (see its own doc comment). Placed ahead
         * of reload_config_if_changed()/the rest of the locked tick body on
         * purpose: an adopted edit must be visible to THIS tick's control
         * math the same as a config reload is (same comment at the old call
         * site, preserved below), and that requires it to have already run
         * before the lock below is taken. */
        reload_live_profile_if_changed();

        /* CLAUDE.md "never hold a module lock across a producer call": the
         * MAX31856/sim-backend read below can block on the bus/thermo owner
         * queue for up to MAX31856_LOCK_TIMEOUT_MS per channel, and every
         * other s_exec.lock caller (safety_link_frames.c's poll via
         * profile_executor_get_status(), HTTP/LCD/telemetry status readers)
         * waits with portMAX_DELAY -- so this read must not run while
         * holding the lock. Peek s_exec.state without the lock first, same
         * tolerated-race pattern as autotune_engine.c's task_entry() peeking
         * s_at.zone_index for other_zone_active_hint: only bother with the
         * SPI/sim read when the peek says RUNNING, since that is the only
         * branch below that consumes it. If the peek disagrees with the
         * definitive state read right after the lock is taken: a run that
         * stopped in this window lands in the not-RUNNING branch and the
         * snapshot is discarded; a run that started (or resumed) in this
         * window skips its control body for this one tick (see the
         * !peek_running skip below) -- never runs it on a missing reading. */
        const bool klog_due = kiln_log_feed_due(); /* LCDIDLE: a kiln log sample is owed (every 30 s, in every state) */
        bool peek_running = (s_exec.state == PROFILE_EXEC_RUNNING);
        ThermoChannelSnapshot pre_lock_snap;
        /* Heat-work cooling tail needs the same pre-lock read after the run ended (hw_live, tolerated-race peek). */
        const bool peek_hw_cool = !peek_running && s_exec.hw_live;
        const bool tick_read = exec_tick_read(peek_running || peek_hw_cool || klog_due); /* ONE read per tick: control, heat-work tail, LCD log, COOLING hook (the service may ask for it too) */
        if (tick_read) {
            thermo_channels_read(s_exec.thermo_bus, &pre_lock_snap);
        }
        kiln_log_feed(tick_read ? &pre_lock_snap : NULL); /* LCDIDLE: the log feeds from this tick's own reading, never a second bus read */
        /* COOLING: the cooling estimate feeds from THIS tick's own reading too (two reads in a tick can pass guard 9's 10 s); outside
         * s_exec.lock (it takes the lock itself, briefly). exec_cooling_feed passes NULL when no read was made. */
        exec_cooling_feed(&pre_lock_snap);

        /* F1/F2: fresh Pico TRIPPED report, read outside s_exec.lock (same
         * rule as the watchdog's safety_link_get_status()). */
        bool pre_lock_pico_tripped = exec_sample_pico_tripped();

        xSemaphoreTake(s_exec.lock, portMAX_DELAY);
        /* F5HOLDERFX4 LOW-2: re-sample after the (unbounded) lock wait and OR it in, so a trip that landed while
         * waiting is seen by aux_fault_drop, io_seg_start_pico and aux_tick_pico this tick. */
        pre_lock_pico_tripped = pre_lock_pico_tripped || exec_sample_pico_tripped();
        TickType_t now = xTaskGetTickCount();
        s_exec.last_tick_tick = now; /* guard 9 -- updated every iteration regardless of run state */
        /* E3k backstop: the engine owns an autotune run and polls profile_executor_at_snapshot() every second. If it
         * stopped (task dead or wedged), stop the heat ourselves: halt() = relays off; a RUNNING run holds no latch. */
        if (s_exec.at_run && s_exec.at_board_lock && s_exec.state == PROFILE_EXEC_RUNNING &&
            (TickType_t)(now - s_exec.at_last_snap_tick) >= pdMS_TO_TICKS(PROFILE_EXEC_AT_SNAPSHOT_WDT_MS)) {
            xSemaphoreGive(s_exec.lock);
            ESP_LOGE(PE_TAG, "autotune run: no engine snapshot for %u ms -- halting the run (relays off)",
                     (unsigned)PROFILE_EXEC_AT_SNAPSHOT_WDT_MS);
            /* LOW-1: this halt is a fault, not an operator Stop: ask the engine for a fault abort first (a pending fault is never upgraded by the
             * operator ask exec_halt_impl makes next; bounded, the engine may be wedged). */
            (void)autotune_engine_abort_bounded("engine snapshot lost", 100u);
            (void)exec_halt_impl(false);
            continue;
        }

        /* E3o (M1): the relay phase runs with the executor IDLE and the engine heating; if the engine stops ticking (task dead or wedged) its
         * heartbeat goes stale: force its relays off and give back its claims and K4. One shot: the board lock is cleared. */
        if (s_exec.at_run && s_exec.at_board_lock && s_exec.state == PROFILE_EXEC_IDLE && s_exec.at_hb_tick != 0 &&
            (TickType_t)(now - s_exec.at_hb_tick) >= pdMS_TO_TICKS(PROFILE_EXEC_AT_SNAPSHOT_WDT_MS)) {
            /* MED-1: a board lock cleared with no operator request is read by the engine as a fault, not an operator Stop (az_relay_tick), so no
             * call into the engine is made here: s_at.lock must never be waited on with s_exec.lock held (a wedged engine is exactly this case). */
            s_exec.at_board_lock = false;
            s_exec.at_stop_off = false; /* M1 */
            s_exec.at_hb_tick = 0;
            xSemaphoreGive(s_exec.lock);
            ESP_LOGE(PE_TAG, "autotune relay phase: no engine heartbeat for %u ms -- forcing its relays off and releasing its claims",
                     (unsigned)PROFILE_EXEC_AT_SNAPSHOT_WDT_MS);
            exec_at_engine_dead_off();
            continue;
        }

        if (s_exec.state != PROFILE_EXEC_RUNNING) {
            tc_hold_bank_clear_thresholds(); /* tcdrop L2: no stale fast-fall detection outside a running firing */
            if (s_exec.state == PROFILE_EXEC_PAUSED && tick_read) exec_pf_sample(&pre_lock_snap); /* PAUSEFIX H1: the paused shared sample (the kiln log's ~30 s read) */
            if (s_exec.hw_live && (peek_running || peek_hw_cool)) {
                heatwork_cooling_tick(now, &pre_lock_snap);
            }
            force_all_relays_off();
            /* honor_leave_on=false unconditionally: PAUSED, FAULTED and every
             * post-DONE tick land here, and none of those is the one clean
             * ending (segment-stepping's DONE branch below) that is allowed
             * to honor a segment's leave_on_at_end -- see io_seg_finish()'s
             * doc comment. A segment already finished (DONE already swept
             * it, or it never started) costs nothing extra here. */
            if (s_exec.state == PROFILE_EXEC_PAUSED) {
                io_segs_pause_all_off(); /* MED-2: off during the pause, unfinished non-blocking segments resume */
            } else {
                io_segs_force_all_off(false);
            }
            /* Spare-relay WP-3: retry a run-end aux OFF whose write failed.
             * Never while PAUSED (a pause holds aux at its last state while no fault is asserted -- see profile_executor_aux_fault_drop()) and a
             * no-op once the write has landed, so it cannot fight a later
             * manual toggle. */
            zone_off_pending_retry();
            if (s_exec.aux_off_pending && s_exec.state != PROFILE_EXEC_PAUSED) {
                force_aux_relays_off();
            }
            /* Backstop for K4, the same shape as the force-off above it: any
             * state that is not RUNNING must not be holding the safety
             * processor's permission to heat, whether or not the transition
             * that got here remembered to release it. Sends at most one
             * frame -- heat_enable_release() only puts anything on the wire
             * on the last-claimant edge, so every tick after the first is
             * free rather than a release frame per tick. PAUSED lands here too, which is what a pause is
             * supposed to mean -- see profile_executor_pause(). */
            exec_not_running_tick_tail(pre_lock_pico_tripped);
            continue;
        }

        /* The peek above missed a transition INTO RUNNING (profile_executor_run()
         * or profile_executor_resume() committed it between the peek and this
         * lock), so no pre-lock reading exists for this tick. Skip the control
         * body for this ONE tick rather than running it on an all-invalid
         * snapshot: an invalid tick would bump every active zone's guard-6
         * sensor_fault_streak, and guard_sensor_fault_debounce_ticks is
         * configurable down to 1 (ZONE_GUARD_DEBOUNCE_TICKS_MAX's range), which
         * would trip SENSOR_INVALID and fault a healthy run on its first tick.
         * Reading the bus here instead would reintroduce the lock-held producer
         * call this peek exists to avoid. Relays are already off (every
         * not-RUNNING tick forced them off), last_tick_tick above still feeds
         * guard 9, and prev_control_tick is left alone: run()/resume() set it
         * at their commit point, so the next tick's dt_ms runs from that
         * commit (about one period plus the peek-to-lock gap), not two. */
        if (!peek_running) {
            xSemaphoreGive(s_exec.lock);
            continue;
        }

        uint32_t dt_ms = ticks_to_ms(now - s_exec.prev_control_tick);
        if (dt_ms == 0) {
            dt_ms = PROFILE_EXECUTOR_TICK_MS;
        }
        s_exec.prev_control_tick = now;
        s_exec.hw_prev_tick = now;
        float dt_s = (float)dt_ms / 1000.0f;
        /* Real elapsed time for this run -- counts through a ramp-lock
         * stall (that's genuine wall-clock time passing while the plan's
         * remaining_s estimate quietly falls behind), only excluded while
         * PAUSED, since this whole block is skipped then. See
         * profile_exec_status_t.total_elapsed_s. */
        exec_tick_account(dt_ms, dt_s); /* elapsed time + COOLING M1 run-length list: same time base (pauses are not ticks) */
        if (s_exec.at_run && s_exec.at_ticks < UINT16_MAX) s_exec.at_ticks++; /* E3h */

        /* TODO relay/IO segments: tick every active NON-BLOCKING segment's
         * own hold timer, independent of whichever ramp/dwell segment is
         * current below -- see io_segs_tick()'s doc comment. */
        io_segs_resume_pending(pre_lock_pico_tripped); /* MED-2: segments kept across a pause */
        io_segs_tick(dt_s);

        /* Review-2 MEDIUM-1: retry pending OFF bits for relays this run does not own. */
        zone_off_pending_retry_running(now);

        /* --- Read every physical channel (raw), then combine per zone
         * (TODO.md 10.8) into that zone's control temperature ------------
         * Two index spaces below on purpose: ch_raw_c/ch_sensor_ok are
         * indexed by physical MAX31856 CHANNEL (whatever the bus/sim
         * backend answered), raw_c/sensor_ok stay indexed by ZONE like
         * every downstream consumer of them already expects (ramp-lock,
         * thermal_guard_input_t below, etc.) -- only their MEANING changed,
         * from "zone zi's one hard-wired channel" to "zone zi's combined
         * reading across every channel its thermo_mask names". Nothing
         * downstream needed to change to pick that up. */
        /* Consume the pre-lock read taken above (the !peek_running case
         * never reaches here -- see the skip right after the not-RUNNING
         * branch). */
        const float *ch_raw_c = pre_lock_snap.raw_c;
        const bool *ch_sensor_ok = pre_lock_snap.ok;
        /* onezone1a: the safety thermocouple as witness (fresh, valid, not borrowed, placement agreed; a held sample is not fresh) */
        j7w_tick(ch_raw_c[THERMO_J7_CHANNEL], ch_sensor_ok[THERMO_J7_CHANNEL] && !pre_lock_snap.held[THERMO_J7_CHANNEL] && thermo_j7_witness_usable(), dt_s);
        float raw_c[MAX31856_CHANNEL_COUNT];    /* per ZONE: this zone's combined raw reading */
        bool zone_on_off[MAX31856_CHANNEL_COUNT]; /* per ZONE: docs/ON_OFF_ZONE.md sec 1 --
                                                    * snapshotted once per tick, same "one consistent
                                                    * picture" reasoning as raw_c/sensor_ok, and handed to
                                                    * thermal_guard_tick() both as this zone's own
                                                    * on_off_zone flag and as every OTHER zone's
                                                    * peer_is_on_off[] so guard 8/cross-zone excludes an
                                                    * on/off zone from both sides of the comparison. */
        bool zone_guard_exempt[MAX31856_CHANNEL_COUNT]; /* on/off OR monitor-only: guards 1/2/3/4/cross-zone are
                                                    * not meaningful for it (no heat commanded, or no
                                                    * setpoint). Guards 5/6/7 still run. */
        bool peer_ok[MAX31856_CHANNEL_COUNT]; /* guard 8 peers: sensor_ok minus ride-through zones (decision 71) */
        bool sensor_ok[MAX31856_CHANNEL_COUNT]; /* per ZONE: true iff >=1 assigned channel is valid --
                                                  * this IS guard 6's extended "invalid" definition
                                                  * (TODO.md 10.8: "all assigned thermocouples for
                                                  * this zone are invalid"), computed once here rather
                                                  * than inside thermal_guard.c, which already takes
                                                  * sensor_ok as an opaque caller-decided bool (see
                                                  * thermal_guard.h's thermal_guard_input_t comment) --
                                                  * nothing in thermal_guard.c needed to change. */
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            raw_c[zi] = NAN;
            sensor_ok[zi] = false;
            peer_ok[zi] = false;
            zone_on_off[zi] = zone_is_on_off(zi);
            s_exec.zones[zi].monitor_only = zone_is_monitor_only(zi);
            zone_guard_exempt[zi] = exec_zone_exempt(zone_on_off[zi], s_exec.zones[zi].monitor_only); /* one rule, shared with the plateau end's peer test */
            if (!s_exec.zones[zi].active) continue;
            /* Live read every tick, not cached in zone_runtime_t -- same
             * "no hardware-safety handover needed" reasoning
             * zones_config_apply_cal()'s per-tick call already relies on:
             * unlike relay_mask, a thermo_mask change never needs a
             * force-off-the-old-mask dance (see reload_zone_config()),
             * because it only ever affects what this zone READS, never
             * what it drives. */
            uint8_t tmask = 0;
            zones_config_get_thermo_mask(zi, &tmask);
            bool valid = false;
            float combined = thermo_combine(ch_raw_c, ch_sensor_ok, THERMO_SNAPSHOT_CHANNELS, tmask, &valid);
            raw_c[zi] = combined;
            sensor_ok[zi] = valid;
            {
                bool zh = false;
                for (uint8_t hc = 0; hc < THERMO_SNAPSHOT_CHANNELS; hc++) zh = zh || ((tmask & (1u << hc)) != 0u && pre_lock_snap.held[hc]);
                s_exec.zones[zi].tc_held = valid && zh; /* tcdrop */
                if (valid && zh) s_exec.at_held_mask = (uint8_t)(s_exec.at_held_mask | (1u << zi));
            }
            peer_ok[zi] = valid && !s_exec.zones[zi].rt_active;
            s_exec.zones[zi].actual_valid = valid;
            {
                /* Offset first, then sheath-lag compensation (tc_lag_comp.c).
                 * tau 0 is an exact passthrough: actual_c == actual_cal_c and
                 * the guard lead is 0, i.e. identical to before this field. */
                zone_runtime_t *zr = &s_exec.zones[zi];
                float cal_c = valid ? zones_config_apply_cal(zi, combined) : NAN;
                float tau_s = 0.0f;
                zones_config_get_tc_sheath_tau(zi, &tau_s);
                bool lag_reset = false;
                /* tcdrop LOW 4: a held reading is not a sample: the lag filter is frozen on it (no rate from a repeated value), the time is banked */
                float est_c = (valid && s_exec.zones[zi].tc_held && tau_s > 0.0f)
                                  ? tc_lag_comp_hold(&zr->tc_lag, cal_c, dt_s)
                                  : tc_lag_comp_step(&zr->tc_lag, tau_s, cal_c, valid, dt_s, &lag_reset);
                if (lag_reset) {
                    zr->pid_sensor_outage = true; /* re-base the PID derivative with the filter */
                }
                zr->actual_cal_c = cal_c;
                exec_cool_slow_step(zr, dt_s);
                zr->actual_c = valid ? est_c : NAN;
                zr->tc_lag_corr_c = valid ? zr->tc_lag.corr_c : 0.0f;
            }

            /* Cross-zone coupling filter (PID_EXPANSION_PLAN.md 2c/Phase 3b,
             * BLOCKING review finding 3): updated exactly once per control
             * tick, via this helper rather than inline inside
             * zone_feedforward() -- see coupling_filter_tick()'s own doc
             * comment for why. */
            coupling_filter_tick(&s_exec.zones[zi], valid, dt_s);
        }
        g1_alone_tick(dt_s); /* TCTWO-ALONE */

        /* --- Config reload (TODO.md 6A.7) ----------------------------------
         * Placed after the readings are stored and before any control math:
         * the bumpless seed a gain change needs is only honest against THIS
         * tick's measurement, and every gain/mode/mask/threshold the passes
         * below read must already be the post-edit one, so an edit can never
         * be half-applied across a single tick's decide/apply split.
         * reload_live_profile_if_changed() ran earlier this same tick,
         * BEFORE s_exec.lock was taken (HIGH-2 review fix, see its call site
         * near the top of this loop and its own doc comment) -- its result
         * is already reflected in s_exec.profile by the time this line
         * runs, same "visible to this tick's control math" property this
         * comment already documents for the config reload below. */
        ridethru_tc_hold_tick(); /* tcdrop: reading-hold thresholds + dropped-reading ride-through entry */
        ridethru_recovery_tick(sensor_ok, dt_s); /* decision 71: 30 s valid reading -> back to the zone's own PID, bumpless */
        reload_config_if_changed();

        if (s_pause_keep_mask != 0u && !s_exec.resume_step) exec_resume_keep_integral(); /* PAUSELIM */
        if (s_exec.resume_step) { /* PAUSEFIX: first tick after a resume, readings fresh */
            if (exec_resume_step_back(sensor_ok)) { s_exec.resume_step = false; s_pause_keep_mask = (s_pause_at_rail) ? (uint8_t)((1u << MAX31856_CHANNEL_COUNT) - 1u) : 0u; /* only bits the loop can clear: a bit that stays set makes the next pause keep the old s_pause_seg_c */ } /* L1: used up only once a driving zone had a valid reading */
        } else {
            exec_pf_running(sensor_ok); /* PAUSEFIX r3: the fall test while running (a slip shortly before a pause) */
        }
        /* --- Ramp-lock (TODO.md 6A.5(d)): is every active, not-already-
         * faulted zone within band of the CURRENT shared target? Only
         * zones still actually being driven count -- a zone that already
         * tripped its own guard is guard 1/2/4/7's problem, not ramp-lock's
         * to also hold the whole firing hostage over. -------------------- */
        bool lock_ok = true;
        uint8_t lagging = 0;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (!s_exec.zones[zi].active || s_exec.zones[zi].faulted) continue;
            /* docs/ON_OFF_ZONE.md sec 1: an on/off zone has no actual_c
             * obligation to a shared setpoint -- leaving it in this loop
             * would let a zone sitting at ambient (or with no thermocouple
             * at all) freeze the whole firing's ramp forever. Hard
             * requirement, not an optimisation. */
            /* SPARE_RELAY_ONOFF_PLAN.md sec 10: a monitor-only zone (relay
             * converted to an aux) cannot heat, so it must not hold the
             * firing's ramp either. Both exclusions are the one shared
             * predicate. */
            if (!profile_executor_zone_drives_run(zi)) continue;
            /* ONE-SIDED (2026-09-03, hot-start defect): only a zone that is
             * COLDER than the shared target by more than the band can hold
             * the lock. A zone that is HOTTER than target by the same
             * amount used to hold it too (fabsf made the two directions
             * bit-identical), but the lock exists to stop the setpoint
             * outrunning a zone that CANNOT KEEP UP -- inherently a
             * one-sided problem. Holding the setpoint back for a zone that
             * is already too hot does not help that zone (it can only
             * passively cool; a frozen setpoint changes nothing about that)
             * and actively denies it the rising setpoint that would let it
             * reconverge from above by the schedule catching up to it. A
             * hot start (e.g. a re-fire soon after a previous run, one zone
             * still 50C+ above a cold baseline target) used to freeze
             * segment_elapsed_s/target_c on tick 1 and never release, since
             * nothing else in the executor ever un-sticks a zone that
             * commands zero duty (guards 1/2/7 all gate on nonzero/>=0.5
             * commanded duty). !sensor_ok[zi] still holds the lock exactly
             * as before -- an invalid reading says nothing about direction
             * and must still stop the ramp. */
            if (exec_ramp_lock_zone_held(sensor_ok[zi], s_exec.target_c, s_exec.zones[zi].trim_applied_c, s_exec.zones[zi].actual_c, EXEC_RAMP_LOCK_BAND_C(zi))) {
                lock_ok = false;
                lagging |= (uint8_t)(1u << zi);
            }
        }
        /* WP-WZ: weak-zone equal-miss release (profile_executor_weak_release.h). Runs on the loop result (the zone decision is
         * exec_ramp_lock_zone_held()), drops released zones from the hold and may release more. */
        ridethru_filter_lock(&lock_ok, &lagging); /* decision 71: a ride-through zone's dead reading must not hold the schedule */
        weak_release_exec_tick(&s_exec, sensor_ok, &lock_ok, &lagging, ramp_assist_cfg_enabled(), ramp_assist_cfg_stretch_max_pct(), dt_s);
        weak_release_lead_tick(&s_exec, sensor_ok, dt_s); /* weaktop: lead back-off while a lagging zone holds the schedule; ends the heating when the lead heat work meets the laggard's shortfall */
        s_exec.ramp_lock_held = !lock_ok;
        s_exec.ramp_lock_lagging_mask = lagging;
        /* Stretch gap cap (owner 2026-12-14): min over lagging zones with a valid reading of actual + guard 4's limit - 2 C. */
        float stretch_cap_c;
        {
            float cap_actual[MAX31856_CHANNEL_COUNT], cap_cfg[MAX31856_CHANNEL_COUNT], cap_band[MAX31856_CHANNEL_COUNT], cap_off[MAX31856_CHANNEL_COUNT];
            uint8_t cap_valid = 0;
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
                cap_actual[zi] = s_exec.zones[zi].actual_c;
                cap_cfg[zi] = s_exec.zones[zi].guard_cfg.drift_hysteresis_c;
                cap_band[zi] = EXEC_RAMP_LOCK_BAND_C(zi);
                cap_off[zi] = s_exec.zones[zi].actual_c - raw_c[zi]; /* guard 4 reads raw_c (NaN counts 0 in the helper) */
                if (sensor_ok[zi]) cap_valid |= (uint8_t)(1u << zi);
            }
            stretch_cap_c = ramp_assist_stretch_cap_c(lagging, cap_valid, MAX31856_CHANNEL_COUNT, cap_actual, cap_cfg, cap_band, cap_off);
        }

        /* Read once per tick, reused below by both the segment-stepping
         * stretch decision and the ramp-assist accounting block further
         * down (removes that block's own duplicate read). */
        bool ramp_assist_on = ramp_assist_cfg_enabled();

        /* PID_EXPANSION_PLAN.md sec 7.1/7.2: sustained-lag detection runs
         * HERE, right after this tick's own lock_ok/lagging are known and
         * BEFORE the stretch decision below reads lag_sustained/lag_held_s/
         * lag_start_actual_c -- not down in the "ramp assist accounting"
         * block further down, which runs after segment-stepping. Moved
         * deliberately (2026-09-03, sec 7.2 landing): auto-stretch's rate
         * computation needs THIS tick's freshly updated lag state, not the
         * previous tick's -- calling ramp_assist_zone_lag_tick() after the
         * stretch decision would make every stretch decision one tick stale,
         * including the tick lag_held_s actually crosses EXEC_SUSTAINED_LAG_S
         * (the stretch would not engage until the tick after). Safe to run
         * this early: lag_tick only reads lagging_now (already final, from
         * the ramp-lock loop just above) and each zone's own actual_c
         * (already this tick's fresh reading, same ordering note lag_tick's
         * own doc comment already relies on) -- it does not depend on
         * anything the segment-stepping block below computes. */
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (!s_exec.zones[zi].active || s_exec.zones[zi].faulted) continue;
            bool lagging_now = (lagging & (1u << zi)) != 0;
            ramp_assist_zone_lag_tick_ex(&s_exec.zones[zi], lagging_now, dt_s, ramp_assist_on);
            arrival_settle_tick(&s_exec.zones[zi], s_exec.zones[zi].actual_c, s_exec.zones[zi].duty, dt_s);
        }
        exec_witness_hot_start_tick(); /* WP7a */
        exec_witness_look_due_tick();  /* WP11: ramp / late look latch (setpoint based) */

        /* --- Ramp/dwell segment stepping (shared across all active zones) - */
        bool segment_changed = false; /* reboot breadcrumb: worth its own NVS write, see below */
        const profile_segment_t *seg = exec_eff_seg();
        /* PID_EXPANSION_PLAN.md sec 7.2: auto-stretch. lock_ok alone (sec
         * 7.1) already guarantees every ramp endpoint is eventually reached
         * by freezing target_c/segment_elapsed_s while a zone lags -- that
         * guarantee is unconditional and untouched below. What this adds:
         * once the lock would otherwise hold INDEFINITELY (a lagging zone's
         * lag_sustained true), and only with the flag on, replace the
         * commanded seg->ramp_c_per_hr with the slowest sustained-lagging
         * zone's own demonstrated achievable rate for this tick's advance,
         * so the setpoint creeps forward at a rate the kiln can actually
         * hold instead of sitting fully still. stretch_rate_c_per_s is the
         * sentinel -1.0f (no stretch, use the strict hold) unless the flag
         * is on and at least one lagging zone qualifies -- see
         * ramp_assist_stretch_rate_c_per_s()'s own doc comment
         * (profile_executor_internal.h). Only relevant to a genuine ramp
         * (positive seg->ramp_c_per_hr); a step segment's instant jump is
         * untouched, same as before this feature existed. */
        float stretch_rate_c_per_s = -1.0f;
        bool stretched_this_tick = false;
        if (!lock_ok && seg->seg_kind == PROFILE_SEG_KIND_ZONE_RAMP && !s_exec.dwelling &&
            seg->ramp_c_per_hr > 0.0f) {
            stretch_rate_c_per_s = ramp_assist_stretch_rate_c_per_s(&s_exec, lagging, ramp_assist_on);
            stretched_this_tick = (stretch_rate_c_per_s >= 0.0f);
        }
        /* Zero unless a ramp is actually being commanded this tick. Falling
         * through this default covers dwelling, a step segment (target_c jumps
         * in one tick -- there is no sustained rate for tau to act on), and
         * ramp-lock: while the lock holds the setpoint deliberately is NOT
         * moving, so paying feedforward for a climb that is not happening
         * would push duty up on exactly the zones the lock is waiting for the
         * laggards to catch up with. */
        s_exec.target_rate_c_per_s = 0.0f;
        s_exec.at_stretching = stretched_this_tick;
        /* EA C3: the arrival gate pauses the dwell timer by restoring these (the stepping fragment
         * below accumulates first and is mirror-checked, so the gate undoes it instead). */
        const uint32_t arrival_elapsed_pre_s = s_exec.segment_elapsed_s;
        const uint16_t arrival_rem_pre_ms = s_exec.segment_elapsed_rem_ms;
        bool arrival_waiting_this_tick = false; /* C3 gate waiting: counts as an active stretch for C7 */
        if (seg->seg_kind == PROFILE_SEG_KIND_RELAY_IO) {
            /* Owner's request, verbatim (profiles_http.h): a relay/IO segment
             * is not a temperature step at all, so none of the ramp-lock
             * machinery above (which exists solely to keep the shared
             * SETPOINT from outrunning a lagging zone) applies to it -- it
             * always advances on wall-clock time, lock_ok or not. target_c/
             * dwelling/segment_elapsed_s (the ZONE_RAMP machine's own state)
             * are deliberately left untouched here. */
            if (!s_exec.io_segs[s_exec.segment_index].active) {
                io_seg_start_pico(s_exec.segment_index, seg, pre_lock_pico_tripped); /* first tick this segment is current */
            }
            bool ready_to_advance;
            if (seg->io_blocking) {
                /* Behaves exactly like a dwell: the shared schedule does not
                 * move to the next segment until this one's own hold time has
                 * elapsed -- "blocking... before the next segment", the
                 * owner's own wording. Reuses segment_elapsed_s (this
                 * segment owns it exclusively while current, same as a
                 * ZONE_RAMP dwell does) rather than the per-segment
                 * remaining_s a non-blocking segment uses, since a blocking
                 * segment's timer IS the schedule's timer. */
                bool io_climbing = false; /* PAUSEFIX M2: after a resume the setpoint climbs back to what it was; the segment timer waits meanwhile */
                if (s_exec.resume_climb && s_resume_climb_seg == (uint8_t)s_exec.segment_index && s_exec.target_c < s_resume_goal_c) {
                    float rr = 0.0f;
                    (void)exec_io_holds_heat(&rr);
                    float climb_c = s_exec.target_c + exec_resume_climb_rate_c_per_hr(rr) / 3600.0f * dt_s;
                    if (climb_c >= s_resume_goal_c) climb_c = s_resume_goal_c;
                    else { io_climbing = true; s_exec.target_rate_c_per_s = exec_resume_climb_rate_c_per_hr(rr) / 3600.0f; }
                    s_exec.target_c = climb_c;
                } else {
                    s_exec.resume_climb = false;
                }
                if (!io_climbing) exec_elapsed_accumulate(&s_exec.segment_elapsed_s, &s_exec.segment_elapsed_rem_ms, dt_s);
                ready_to_advance = s_exec.segment_elapsed_s >= seg->dwell_min * 60u;
            } else {
                /* "Runs WITH the next segment": advance on the very same tick
                 * it starts. Its own on/off state keeps running afterward,
                 * independent of segment_index -- see io_segs_tick() above. */
                ready_to_advance = true;
            }
            if (ready_to_advance) {
                if (seg->io_blocking) {
                    /* A blocking segment's own command always ends the moment
                     * the schedule moves past it -- there is nothing else
                     * still "running alongside" it for leave_on_at_end to
                     * apply to (validate_io_segment() already refuses that
                     * flag on a blocking segment at save time; this is belt
                     * and braces, not a second decision point). */
                    io_seg_finish(s_exec.segment_index, false);
                }
                s_exec.segment_index++;
                s_exec.wzr_finish_req = false; /* weaktop: a pending heating end (no usable zone yet) never ends a later segment */
                s_exec.segment_elapsed_s = 0;
                s_exec.segment_elapsed_rem_ms = 0;
                segment_changed = true;
                if (s_exec.segment_index >= s_exec.profile.segment_count) {
                    exec_enter_terminal_state(PROFILE_EXEC_DONE);
                    force_all_relays_off();
                    /* The one path allowed to honor leave_on_at_end: the
                     * schedule reached its own natural end with every
                     * segment accounted for, exactly as planned. */
                    io_segs_force_all_off(true);
                    release_profile_relay_claim();
                    run_snapshot_buf_t done_snap;
                    capture_run_snapshot(&done_snap);
                    xSemaphoreGive(s_exec.lock);
                    exec_run_state_note(RUN_STATE_PHASE_DONE, &done_snap.snap);
                    if (!s_exec.at_run && cfg_fs_is_available()) { /* E3h: an autotune run is no firing */
                        /* FILESYSTEM.md dual-write window: this run reached a genuine
                         * completion with cfg_fs live -- counts toward the exit criterion's
                         * "one complete firing run file-backed" leg. Sticky/idempotent. */
                        dualwrite_window_note_firing_complete();
                    }
                    continue;
                }
                seg = exec_eff_seg();
            }
        } else if (lock_ok || stretched_this_tick || (s_exec.at_end_hold_req && s_exec.dwelling) ||
                   exec_hold_over_under_lock(&s_exec, ramp_assist_on, ramp_assist_cfg_stretch_max_pct())) { /* the ramp lock must not hide the +0.20 cone end of the peak hold */
            exec_elapsed_accumulate(&s_exec.segment_elapsed_s, &s_exec.segment_elapsed_rem_ms, dt_s);
            if (!s_exec.dwelling) {
                bool ramp_reached = false;
                float ramp_rate_c_per_s = 0.0f;
                /* PID_EXPANSION_PLAN.md sec 7.2: while stretched_this_tick the target advances at the achievable rate instead of the commanded one; the 'reached' clamp to seg->target_c and the dwelling handoff below are identical either way. */
                float new_target = exec_ramp_step_target_c(s_exec.target_c, seg->target_c, seg->ramp_c_per_hr, stretched_this_tick, stretch_rate_c_per_s, stretch_cap_c, dt_s, &ramp_reached, &ramp_rate_c_per_s);
                /* The rate actually driving target_c this tick, signed, in the units the feedforward term wants. Only claimed while the ramp still has distance left: the tick that arrives is already a partial one, and the ticks after it are a dwell. */
                if (!ramp_reached) s_exec.target_rate_c_per_s = ramp_rate_c_per_s;
                s_exec.target_c = new_target;
                if (s_exec.target_c == seg->target_c) {
                    s_exec.dwelling = true;
                    /* CL-03: remember if the dwell starts with a zone still above target (descending
                     * segment, free cool); the dwell timer then waits, see the dwelling branch. */
                    s_exec.dwell_arrived_hot = ramp_assist_zones_above_band(&s_exec);
                    s_exec.hold_clock_started = false;
                    s_exec.hh_arrived = false;
                    s_exec.hh_wall_s = 0.0f;
                    s_exec.segment_elapsed_s = 0;
                s_exec.segment_elapsed_rem_ms = 0;
                    /* PID_EXPANSION_PLAN.md sec 7.3: dwell credit spend, at
                     * the single point this shared schedule actually enters
                     * a dwell. Resets every active zone's banked dwell_
                     * credit_s (see ramp_assist_dwell_credit_spend()'s own
                     * doc comment for why that reset is unconditional even
                     * with the flag off) and, ONLY when ramp_assist_cfg_
                     * enabled() is true, records how much of dwell_min this
                     * dwell's ready_to_advance check below will treat as
                     * already satisfied. With the flag off this is always
                     * 0.0f, so the check below is bit-identical to before
                     * this feature existed. */
                    s_exec.dwell_credit_applied_s = ramp_assist_dwell_credit_spend(
                        &s_exec, (float)(seg->dwell_min * 60u), ramp_assist_cfg_enabled());
                    /* PID_EXPANSION_PLAN.md sec 7.6, replacing the earlier
                     * "circular-dwell hazard" freeze (2026-09-03): credit
                     * banked AFTER this point (during this very dwell) is now
                     * deliberately ALLOWED to shorten this same dwell -- the
                     * owner's decision, because the freeze made the terminal
                     * dwell's banked credit (the heavy-load motivating case)
                     * permanently unspendable, there being no "next" dwell to
                     * apply it to. What used to be an unconditional freeze is
                     * now BOUNDED instead: dwell_credit_cap_s below fixes the
                     * ceiling once, right here, so no amount of later top-up
                     * can widen it, and the `else` branch's target_reached
                     * check (ramp_assist_dwell_target_reached()) means no
                     * amount of credit can end the dwell before the zone is
                     * physically there. See EXEC_DWELL_CREDIT_MAX_FRACTION's
                     * own doc comment (profile_executor_internal.h) for the
                     * full two-bound argument. dwell_credit_applied_s itself
                     * stays a one-time entry snapshot, exactly as before --
                     * only what the `else` branch DOES with it changed. */
                    s_exec.dwell_credit_cap_s = (float)(seg->dwell_min * 60u) * EXEC_DWELL_CREDIT_MAX_FRACTION;
                    if (s_exec.dwell_credit_applied_s > s_exec.dwell_credit_cap_s) {
                        s_exec.dwell_credit_applied_s = s_exec.dwell_credit_cap_s;
                    }
                    if (exec_credit_suppressed(s_exec.segment_index)) s_exec.dwell_credit_applied_s = 0.0f; /* HOLD60-COLD: every firing; the status' remaining time then shows the programmed hold */
                }
            } else {
                bool resume_climbing = false; /* PAUSEFIX: the hold's setpoint is still climbing back after a resume */
                if (s_exec.resume_climb && s_resume_climb_seg == (uint8_t)s_exec.segment_index && !s_exec.wzr_finish_req && s_exec.target_c < seg->target_c) {
                    const float climb_c_per_s = exec_resume_climb_rate_c_per_hr(seg->ramp_c_per_hr) / 3600.0f;
                    float climb_c = s_exec.target_c + climb_c_per_s * dt_s;
                    if (climb_c >= seg->target_c) climb_c = seg->target_c;
                    else { resume_climbing = true; s_exec.target_rate_c_per_s = climb_c_per_s; }
                    s_exec.target_c = climb_c;
                } else {
                    s_exec.resume_climb = false;
                    if (!s_exec.wzr_finish_req) s_exec.target_c = seg->target_c; /* weaktop: a heating end keeps the lowered shared setpoint, the cool starts from the lowered target (lowest reading, or before a rate-controlled cool the highest lead's commanded setpoint) */
                }
                /* EA C3 (docs/ELEMENT_AGING_PLAN.md F2), stretch on, heating segment only: the
                 * dwell timer counts only once every driving zone has arrived (one-sided band) or
                 * settled at a steady offset. Waiting spends the stretch budget; when it runs out
                 * the gate opens (old behaviour) and the shortfall is recorded. Stretch off: this
                 * block does nothing. */
                bool arrival_wait = arrival_gate_tick(&s_exec, ramp_assist_on, ramp_assist_cfg_stretch_max_pct(), dt_s);
                arrival_waiting_this_tick = arrival_wait;
                /* Hold-stretch B2: on the witness (cone) peak segment the hold timer starts when the MEDIAN zone has arrived and then runs on
                 * (latched until the next dwell); the gate, its stretch budget and the guard deferral (arrival_waiting_this_tick) still wait for the rest. */
                bool timer_wait = arrival_wait;
                timer_wait = hold_clock_wait_tick(&s_exec, arrival_wait);
                timer_wait = timer_wait || resume_climbing; /* PAUSEFIX: the hold time counts only once the setpoint is back at the hold */
                if (timer_wait) {
                    s_exec.segment_elapsed_s = arrival_elapsed_pre_s;
                    s_exec.segment_elapsed_rem_ms = arrival_rem_pre_ms;
                }
                /* CL-03: hold the dwell TIMER (not the setpoint) until every driving zone is within the
                 * band of target; restarts the count so the hold is timed at temperature. */
                bool dwell_too_hot = resume_climbing ? false : ramp_assist_dwell_too_hot_tick(&s_exec, dt_s); /* M4: the step back puts a hotter zone over the band on purpose; held time is never lost to it */
                if (dwell_too_hot) {
                    s_exec.segment_elapsed_s = 0;
                    s_exec.segment_elapsed_rem_ms = 0;
                }
                /* PID_EXPANSION_PLAN.md sec 7.6: bounded in-dwell credit.
                 * nominal_s is the un-credited floor -- reaching it always
                 * ends the dwell, credit or not, exactly as before sec 7.3
                 * ever existed (this is what keeps a credit-less run, or any
                 * run with ramp_assist_cfg_enabled() == false, bit-identical:
                 * total_spend_s below is 0.0f in both those cases, since
                 * dwell_credit_applied_s was never set above cap_s == 0 and
                 * ramp_assist_dwell_credit_peek_min_s() only ever sees zones
                 * whose dwell_credit_s ramp_assist_dwell_credit_tick() left
                 * at 0 -- see that function's own gate). credited_threshold_s
                 * is the EARLY-exit floor credit can buy, never used alone:
                 * it only takes effect together with target_reached (Bound
                 * 2), so a credited exit can happen before nominal_s, but
                 * never before the zone is physically at target_c. */
                uint32_t nominal_s = seg->dwell_min * 60u;
                float total_spend_s = exec_dwell_credit_total_spend_s(s_exec.segment_index); /* 0 in every firing (HOLD60-COLD) */
                uint32_t credited_threshold_s = (total_spend_s >= (float)nominal_s)
                    ? 0u : nominal_s - (uint32_t)total_spend_s;
                bool target_reached = ramp_assist_dwell_target_reached(&s_exec);
                bool dwell_done = exec_dwell_done(dwell_too_hot, timer_wait, s_exec.segment_elapsed_s, nominal_s,
                                                  credited_threshold_s, target_reached);
                const bool timed_end = dwell_done; /* ended by time / credit / arrival: not by heat work or the engine, which are not a miss */
                bool wzr_end = false; /* weaktop: this dwell ends because the weak-release heating end fired */
                if (!dwell_done && exec_hold_heat_tick(&s_exec, dt_s)) dwell_done = true; /* peakfix part H: the coldest driving zone has the planned heat work (time end stays the upper bound) */
                if (s_exec.at_end_hold_req) { /* E3h: the engine ends this hold */
                    wzr_end = weak_release_take_end(&s_exec);
                    dwell_done = true;
                }
                if (dwell_done) {
                    arrival_gate_peak_end(&s_exec, timed_end); /* M1: a miss at the end of the peak hold is told (web, LCD, boot notice); a peak with the planned heat work is told nothing */
                    weak_release_advance_segment(&s_exec, wzr_end, arrival_wait && !timer_wait); /* B2 median-rule short end, or the weaktop lead-rule end (own reason in weak_release); segment_index++ */
                    if (s_exec.segment_index >= s_exec.profile.segment_count) {
                        exec_enter_terminal_state(PROFILE_EXEC_DONE);
                        force_all_relays_off();
                        /* This is ALSO a clean end -- the run's LAST segment
                         * happened to be a ZONE_RAMP dwell, but an earlier
                         * non-blocking relay/IO segment may still be active
                         * and running alongside it (that's the whole point of
                         * non-blocking). Same one path allowed to honor
                         * leave_on_at_end as the RELAY_IO branch's own DONE
                         * transition above -- see io_seg_finish()'s doc
                         * comment. */
                        io_segs_force_all_off(true);
                        release_profile_relay_claim();
                        /* A clean end, and it MUST be recorded as one: a
                         * completed firing whose record still says RUNNING
                         * would greet the next boot as an interrupted one and
                         * teach the operator to ignore the warning. */
                        run_snapshot_buf_t done_snap;
                        capture_run_snapshot(&done_snap);
                        xSemaphoreGive(s_exec.lock);
                        exec_run_state_note(RUN_STATE_PHASE_DONE, &done_snap.snap);
                        if (!s_exec.at_run && cfg_fs_is_available()) { /* E3h: an autotune run is no firing */
                            /* FILESYSTEM.md dual-write window: this run reached a genuine
                             * completion with cfg_fs live -- counts toward the exit criterion's
                             * "one complete firing run file-backed" leg. Sticky/idempotent. */
                            dualwrite_window_note_firing_complete();
                        }
                        continue;
                    }
                    s_exec.dwelling = false;
                    s_exec.segment_elapsed_s = 0;
                s_exec.segment_elapsed_rem_ms = 0;
                    seg = exec_eff_seg();
                    /* target_c stays where it is -- that's the new segment's ramp start. */
                    /* A segment boundary is the transition that most changes
                     * what an interrupted record would say, so it gets its own
                     * write rather than waiting for the periodic refresh. */
                    segment_changed = true;
                }
            }
        }

        /* --- Firing quality stats accumulation (PID_EXPANSION_PLAN.md Phase
         * 7a), per active zone --------------------------------------------
         * Placed here: target_c/dwelling/segment_index are already final for
         * this tick (the segment-stepping block above has run), and
         * s_exec.zones[zi].actual_c/actual_valid were set by the reading
         * loop earlier this same tick. The per-zone math itself lives in
         * firing_stats_zone_tick() (a few hundred lines up, pure and
         * argument-driven) specifically so a host test can drive a synthetic
         * error sequence through it tick-by-tick without a real FreeRTOS
         * task loop -- see that function's own doc comment. */
        s_exec.fs_target_min_c = isnan(s_exec.fs_target_min_c) ? s_exec.target_c : fminf(s_exec.fs_target_min_c, s_exec.target_c);
        s_exec.fs_target_max_c = isnan(s_exec.fs_target_max_c) ? s_exec.target_c : fmaxf(s_exec.fs_target_max_c, s_exec.target_c);
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (!s_exec.zones[zi].active || s_exec.zones[zi].faulted) continue;
            /* Heat work: every non-faulted zone with a temperature, monitor-only included. */
            heatwork_accumulate(&s_exec.zones[zi].hw, s_exec.zones[zi].actual_cal_c, s_exec.zones[zi].actual_valid, dt_s, true);
            if (s_exec.zones[zi].monitor_only) continue; /* no setpoint tracking to score */
            exec_score_zone_tick(zi, dt_s); /* E3g (Q16): a no-op for an autotune run */
        }

        /* --- Ramp assist (PID_EXPANSION_PLAN.md sec 7): sec 7.3's dwell-
         * credit ACCRUAL, per zone, ALWAYS -- and auto-stretch time
         * accounting, gated on the flag. Sustained-lag detection itself
         * (ramp_assist_zone_lag_tick()) already ran earlier this tick, right
         * after lock_ok/lagging were computed -- see that call site's own
         * comment for why it had to move ahead of the segment-stepping
         * block instead of living here alongside dwell-credit/stretch-
         * accounting. Placed here for the same reason the firing-stats loop
         * just above is: target_c/dwelling/segment_index and every zone's
         * actual_c/lagging bit are already final for this tick. See
         * profile_executor_ramp_assist.c's own doc comment for why neither
         * call below (dwell-credit SPEND is the exception -- see the
         * dwelling-transition code above) is new schedule-altering control
         * behaviour. */
        {
            /* ramp_assist_on: read once, further up this tick (before
             * segment-stepping needed it too) -- not re-read here. */
            /* stretch_ramping_now stays gated on !s_exec.dwelling -- sec 7.2's
             * auto-stretch time accounting is explicitly "during an actual
             * ramp, not a dwell" (see profile_executor_ramp_assist.c's own
             * doc comment on ramp_assist_stretch_tick()) and that is
             * untouched by the sec 7.3 extension below. */
            bool stretch_ramping_now = (seg->seg_kind == PROFILE_SEG_KIND_ZONE_RAMP) && !s_exec.dwelling;
            /* credit_ramping_now: PID_EXPANSION_PLAN.md sec 7.3 extension
             * (2026-09-03) -- deliberately DOES NOT check !s_exec.dwelling.
             * See ramp_assist_credit_should_accrue()'s own doc comment
             * (profile_executor_internal.h) for the gap this closes (ramp-
             * lock releases, ending the ramp step, at a much wider band than
             * credit's own in_band test, so a heavily-lagging zone routinely
             * starts dwelling before it ever enters the credit band) and the
             * hazard it does NOT create (credit banked during this segment's
             * OWN dwell cannot shorten that same dwell -- dwell_credit_
             * applied_s below is captured exactly once, at dwell entry, and
             * every subsequent tick's threshold check reuses that frozen
             * value; it is never recomputed from a live dwell_credit_s). */
            bool credit_ramping_now = ramp_assist_credit_should_accrue(seg->seg_kind);
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
                if (!s_exec.zones[zi].active || s_exec.zones[zi].faulted) continue;
                /* NOT `lagging` (the 25C ramp-lock mask) -- that band decides
                 * when the schedule freezes and dwell credit must not be
                 * re-tied to it (it made credit and in_band mutually
                 * exclusive; see ramp_assist_dwell_credit_tick()'s doc
                 * comment, profile_executor_internal.h, and profile_executor_
                 * ramp_assist.c). Credit's own gate is "behind schedule at
                 * all", against the moving s_exec.target_c. */
                if (s_exec.zones[zi].monitor_only) continue;
                exec_credit_zone_tick(zi, credit_ramping_now, seg->target_c, dt_s); /* seg->target_c, not s_exec.target_c: see the helper */
            }
            ramp_assist_stretch_tick(&s_exec, s_exec.segment_index, ramp_assist_on, stretch_ramping_now,
                                     s_exec.ramp_lock_held, dt_s);
        }
        /* E3z-F3: the dwell-arrival wait holds the schedule this tick (never the ramp lock: freezing there starved the lagging zone, lock 4.3 -> 9 h): below-target zones do not wind their integral.
         * Not for an executor autotune run (the bootstrap PI and its bring-up are unchanged). */
        s_exec.schedule_held = exec_schedule_held_for(s_exec.at_run, arrival_waiting_this_tick);

        /* --- Per-zone approach-rate cap (PID_EXPANSION_PLAN.md sec 3.6d /
         * PER_ZONE_TARGET_DESIGN_STUDY.md option (b)): update each active
         * zone's own effective_target_c toward the shared s_exec.target_c,
         * before the control-mode pass below reads it. Deliberately runs
         * AFTER segment-stepping (s_exec.target_c is this tick's final
         * value) and BEFORE the per-zone pass (feedforward/PID/guard all
         * need the freshly updated value, not last tick's).
         *
         * Uncapped (zones_config_get_approach_rate_cap_c_per_hr() answers
         * 0, the default and every zone before this field existed):
         * effective_target_c is simply set to s_exec.target_c, unconditionally
         * -- no rate limit, no stored state carried between ticks, bit-
         * identical to reading s_exec.target_c directly.
         *
         * Capped: effective_target_c moves toward s_exec.target_c by at most
         * cap_c_per_hr * dt_s/3600 this tick, in whichever direction closes
         * the gap -- this is what makes the cap ONLY EVER TIGHTEN the
         * segment's own commanded rate: if cap_c_per_hr is numerically >=
         * the rate s_exec.target_c is actually moving at this tick,
         * max_step >= the gap every tick, so effective_target_c tracks
         * s_exec.target_c exactly and the cap is a no-op, exactly as
         * PER_ZONE_TARGET_DESIGN_STUDY.md's option (b) requires ("can only
         * ever tighten... never loosen"). Only when the segment's own rate
         * (or a step-segment's instant jump, or a dwell's already-arrived
         * target) would require a larger single-tick move than the cap
         * allows does effective_target_c lag behind, continuing to close
         * the gap on later ticks even after the shared schedule has moved on
         * to a dwell -- "reached... just reached later for the capped zone,"
         * per the design study's own description of this option. */
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (!s_exec.zones[zi].active || s_exec.zones[zi].faulted) continue;
            zone_runtime_t *z = &s_exec.zones[zi];
            float cap_c_per_hr = 0.0f;
            (void)zones_config_get_approach_rate_cap_c_per_hr(zi, &cap_c_per_hr);
            z->effective_target_c = exec_approach_cap_next_target_c(z->effective_target_c, s_exec.target_c, cap_c_per_hr, dt_s, s_exec.wzr_lowered);
        }

        zone_trim_applied_tick(dt_s); /* WP6a: slew each zone's applied peak trim (all zeros: no-op) */

        /* C3: refresh every active zone's feedforward K/tau at its commanded setpoint (loss-model zones only) once,
         * before any zone's control tick, so the coupled-neighbour solve and each zone's own taper/feedforward all
         * read the same K/tau this tick. */
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (!s_exec.zones[zi].active || s_exec.zones[zi].faulted) continue;
            zone_refresh_ff_model_at(zi, zone_commanded_setpoint_c(&s_exec.zones[zi], zi));
        }

        /* --- Control mode, per active zone (pass 1: decide, don't apply yet)
         * -------------------------------------------------------------------
         * Split from the apply+guard pass below so the load cap (TODO.md
         * 6A.5 load-staggering) can see every active zone's raw want-on
         * before deciding which ones actually get the relay this tick. */
        bool want_relay_on[MAX31856_CHANNEL_COUNT] = {0};
        /* heater_state as it stood BEFORE this tick's heater_output_duty()/
         * heater_output_bangbang() call, so the load-cap loop below can hand
         * a denied zone back the "decided OFF" outcome through
         * heater_output_note_denied() (HP-02 pass-1 window-advance fix,
         * 2026-09-27). */
        bool relay_on_before_tick[MAX31856_CHANNEL_COUNT] = {0};
        uint32_t cycles_before_tick[MAX31856_CHANNEL_COUNT] = {0};
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (!s_exec.zones[zi].active || s_exec.zones[zi].faulted) continue;
            zone_runtime_t *z = &s_exec.zones[zi];
            relay_on_before_tick[zi] = z->heater_state.relay_on;
            cycles_before_tick[zi] = z->heater_state.cycle_count;
            z->relay_denied_reason = PROFILE_EXEC_RELAY_DENIED_NONE; /* re-derived every tick below */

            float duty = 0.0f;
            z->last_pid_terms = (pid_terms_t){0}; /* only ZONE_CONTROL_MODE_PID/PID_FUZZY below fill this in */
            if (s_exec.zones[zi].monitor_only) {
                /* Monitor-only (SPARE_RELAY_ONOFF_PLAN.md sec 10): no PID, no
                 * output, no heater_state movement. Its thermocouple is still
                 * read above and the guards below still run. */
                z->duty = 0.0f;
                z->cooling_limited_hold_s = 0.0f;
                z->cooling_limited = false;
                continue;
            }
            if (z->rt_active) {
                /* decision 71: ride-through zone: no PID; ridethru_pass1() below sets its duty from the neighbour. */
                z->duty = 0.0f;
                z->cooling_limited_hold_s = 0.0f;
                z->cooling_limited = false;
                continue;
            }
            if (zone_on_off[zi]) {
                /* HP-02 root cause (bench, 2026-09-25..27, ESP 0fb8ad98): an
                 * on/off-typed zone whose control_mode is still PID used to
                 * fall into the switch below and run the full PID/PWM chain
                 * -- z->duty read 1.00 and heater_state marched through
                 * windows -- while its relay was owned entirely by the on/off
                 * decision path further down (apply_relay() is never called
                 * for an on/off zone from the heater apply loop), so the
                 * dashboard showed a zone calling for full heat that could
                 * never heat, with nothing else set. docs/ON_OFF_ZONE.md
                 * sec 3: an on/off zone's relay follows its rules and the
                 * failsafe, never a PID output. Report duty 0 and leave
                 * heater_state alone; the on/off path keeps its own
                 * cycle_count mirror below. */
                z->duty = 0.0f;
                z->cooling_limited_hold_s = 0.0f;
                z->cooling_limited = false;
                continue;
            }
            /* E3i: bootstrap PI accounting + ramp-to-hold unwind (autotune bootstrap zones only). Before the mode switch so a
             * gain change lands before pid_fuzzy_prepare_gains() copies the gains into its per-tick config. */
            if (z->control_mode == ZONE_CONTROL_MODE_PID || z->control_mode == ZONE_CONTROL_MODE_PID_FUZZY)
                at_bp_pre_tick(z, zi, sensor_ok[zi], dt_s);
            switch (z->control_mode) {
            case ZONE_CONTROL_MODE_PID: {
                /* &z->pid_cfg directly -- no copy, no adjustment. Bit-for-bit
                 * the same call this always was; see pid_family_zone_tick()'s
                 * header comment for why the body moved but the behavior
                 * didn't. */
                duty = pid_family_zone_tick(z, zi, &z->pid_cfg, sensor_ok[zi], dt_s, dt_ms,
                                            &want_relay_on[zi]);
                break;
            }
            case ZONE_CONTROL_MODE_PID_FUZZY: {
                /* strength_pct == 0 (or a non-finite error/rate -- faulted
                 * thermocouple) makes pid_fuzzy_prepare_gains() hand back
                 * z->pid_cfg's own kp/ki/kd unchanged (pid_fuzzy_adjust()'s
                 * documented contract), so this path degrades to exactly the
                 * PID case above at the safe default -- same call, same
                 * shared body, only the gains it's given can differ. */
                pid_cfg_t fuzzy_cfg;
                /* docs/audits/simc_sole_gain_writer_2026-09-14.md, Option B:
                 * freeze fuzzy (force strength_pct to 0 for this tick) only
                 * while this zone is BOTH dwelling and opted into adaptive
                 * tuning -- s_exec.dwelling is the same single, module-wide
                 * flag adaptive_tune.c's own dwell_just_entered detection
                 * relies on (see that file's comment on why one shared flag
                 * is a valid proxy for "this zone is in a dwell adaptive_
                 * tune.c may harvest"), so this is exactly the window that
                 * module's settle/observation logic can turn into a K_dc
                 * training point. Fuzzy stays fully active on every ramp,
                 * approach, and on any zone not opted into adaptive tuning. */
                bool harvest_freeze = exec_fuzzy_harvest_freeze(zi);
                pid_fuzzy_prepare_gains(z, zi, harvest_freeze, dt_s, &fuzzy_cfg);
                duty = pid_family_zone_tick(z, zi, &fuzzy_cfg, sensor_ok[zi], dt_s, dt_ms,
                                            &want_relay_on[zi]);
                break;
            }
            case ZONE_CONTROL_MODE_BANGBANG: {
                bool want_raw = z->relay_commanded_on;
                if (sensor_ok[zi]) {
                    /* PID_EXPANSION_PLAN.md sec 3.6d: z->effective_target_c,
                     * this zone's own (possibly rate-capped) commanded
                     * setpoint, control-mode-agnostic same as the PID path
                     * above -- a capped BANGBANG zone stops calling for heat
                     * once it reaches its OWN capped setpoint rather than the
                     * shared destination every other zone may already be
                     * dwelling at. Uncapped, bit-identical to s_exec.target_c. */
                    float setpoint_c = zone_commanded_setpoint_c(z, zi);
                    if (z->actual_c < setpoint_c - EXEC_BANGBANG_HYSTERESIS_C(zi)) {
                        want_raw = true;
                    } else if (z->actual_c > setpoint_c + EXEC_BANGBANG_HYSTERESIS_C(zi)) {
                        want_raw = false;
                    }
                } else {
                    want_raw = false; /* no trustworthy reading -> never command heat */
                }
                want_relay_on[zi] = heater_output_bangbang(&z->heater_state, &z->heater_cfg, want_raw, dt_ms);
                duty = want_relay_on[zi] ? 1.0f : 0.0f;
                /* Cooling-limited is a PID-mode-only diagnostic (see its
                 * field comment) -- clear it rather than let a stale true
                 * from a PID period before a mode switch linger. */
                z->cooling_limited_hold_s = 0.0f;
                z->cooling_limited = false;
                break;
            }
            case ZONE_CONTROL_MODE_OFF:
            default:
                want_relay_on[zi] = false;
                duty = 0.0f;
                z->cooling_limited_hold_s = 0.0f;
                z->cooling_limited = false;
                break;
            }
            z->duty = duty;
        }

        ridethru_pass1(want_relay_on, dt_ms); /* decision 71: after every working zone's duty is known */

        /* --- Load cap (TODO.md 6A.5 load-staggering): if more active zones
         * want on than zones_config_get_max_simultaneous_relays() allows,
         * suppress the excess -- lowest deferred_on_ms (least "owed") first,
         * so debt self-corrects over time instead of one zone starving
         * forever. Suppressed PID zones accumulate the denied on-time in
         * deferred_on_ms and get it back on their own next window (pass 1,
         * above, next tick); bang-bang zones accumulate it too but it's
         * never paid back -- no window to pay it into, so it's a documented
         * "lost, not deferred" gap for that mode only. 0 = unlimited,
         * unchanged/no-op behavior (matches every run before this pass). */
        uint8_t cap = zones_config_get_max_simultaneous_relays();
        if (cap > 0) {
            uint8_t wanted = 0;
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
                if (s_exec.zones[zi].active && !s_exec.zones[zi].faulted && want_relay_on[zi]) wanted++;
            }
            while (wanted > cap) {
                int8_t victim = -1;
                for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
                    if (!s_exec.zones[zi].active || s_exec.zones[zi].faulted || !want_relay_on[zi]) continue;
                    if (victim < 0 || s_exec.zones[zi].deferred_on_ms < s_exec.zones[victim].deferred_on_ms) {
                        victim = (int8_t)zi;
                    }
                }
                if (victim < 0) break; /* shouldn't happen given wanted > cap, but don't loop forever */
                want_relay_on[victim] = false;
                s_exec.zones[victim].deferred_on_ms += (float)dt_ms;
                /* Pass 1 already recorded this zone's relay as ON in
                 * heater_state (heater_output_duty()/_bangbang() run before
                 * the cap can deny). Without this, the min-on hold defended
                 * an on-time that never reached the contacts and cycle_count
                 * counted a switch that never happened. Rewind to the
                 * "decided OFF" outcome from the pre-tick snapshot. */
                heater_output_note_denied(&s_exec.zones[victim].heater_state,
                                          relay_on_before_tick[victim], cycles_before_tick[victim]);
                s_exec.zones[victim].relay_denied_reason = PROFILE_EXEC_RELAY_DENIED_LOAD_CAP;
                wanted--;
            }
        }

        /* --- Apply relays + guards, per active zone -------------------------- */
        bool run_faulted_this_tick = false;
        /* docs/ON_OFF_ZONE.md sec 6: an on/off zone counts toward
         * max_simultaneous_relays (a contactor coil draws the same current
         * whatever it switches) but is suppressed LAST -- only after every
         * heater has already been considered by the pass-1 load-cap loop
         * above. want_relay_on[] at this point already reflects that cap-
         * adjusted heater decision (an on/off zone's own want_relay_on[]
         * entry is the pass-1 default false: pass 1 skips on/off zones
         * outright since the HP-02 fix -- it is decided below, per zone,
         * AFTER this count is taken), so seeding the running
         * count from it and growing it as on/off zones are granted a relay
         * below gives on/off zones the cap's last, unclaimed slots without
         * ever revisiting a heater's already-decided state. Denial is
         * logged, never deferred (there is no window to repay a denied
         * on/off cycle into -- see the pass-1 load-cap comment for the same
         * point about bang-bang zones). cap == 0 is unlimited, unchanged. */
        uint8_t on_off_cap = zones_config_get_max_simultaneous_relays();
        uint8_t relays_on_count = 0;
        if (on_off_cap > 0) {
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
                if (s_exec.zones[zi].active && !s_exec.zones[zi].faulted && want_relay_on[zi]) {
                    relays_on_count++;
                }
            }
            /* RELAYSTEP L2: relays held ON by active relay steps take a slot like a spare output;
             * the step itself is never denied (an explicit command), it only squeezes on/off devices. */
            for (uint8_t b = 0; b < KILN_IO_RELAY_COUNT; b++) {
                if ((exec_io_segment_relay_mask() & (uint8_t)(1u << b)) != 0) {
                    relays_on_count++;
                }
            }
        }
        guard3_ct_refresh(); /* H2/L6: one link status read and one param scan per tick */
        if (s_exec.weld.phase == WELD_START) { /* WELD-REPORT: the start check; every zone relay is held off by apply_relay() until it ends */
            const int wv = weld_exec_tick(dt_s, s_exec.k4_closed_s);
            if (wv == WELD_STUCK) {
                exec_weld_refuse(s_exec.weld.stuck_mask);
                run_faulted_this_tick = true;
            } else if (wv == WELD_CLEAR) {
                s_exec.weld_notice_mask &= (uint8_t)~s_exec.weld.clear_mask; /* looked at and found nothing: that zone's old notice goes; a zone not looked at keeps it */
            }
            exec_weld_hold_pulses(want_relay_on, relay_on_before_tick, cycles_before_tick);
        }
        tcstep_clock(dt_s); /* tcstep: one shared 10 s sample clock for every zone */
        /* G4CLIMB / C10G4 L2: every zone's plateau history is ticked here, in its own loop before any guard, so a trip in an early zone never leaves its neighbours' buckets one tick (up to one bucket) behind; the guard's own reading scale */
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (s_exec.zones[zi].active && !s_exec.zones[zi].faulted) plateau_hist_tick(&s_exec.plateau[zi], raw_c[zi], dt_s);
        }
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && !run_faulted_this_tick; zi++) {
            if (!s_exec.zones[zi].active || s_exec.zones[zi].faulted) continue;
            zone_runtime_t *z = &s_exec.zones[zi];

            /* On/off zones are NOT applied here -- their relay command is
             * decided below (after this tick's own guard 5/6 result is
             * known) and applied there instead. Heater zones are
             * unaffected: this call and its position are bit-identical to
             * before this feature existed. */
            /* Firing review 2026-10-09 item 2: a heater zone's relay is
             * written AFTER this tick's thermal_guard_tick(), so a tripping
             * reading never produces an ON write followed by the guard's OFF.
             * The guards only need to know whether heat is authority-blocked
             * this tick, a pure query that apply_relay() repeats for its own
             * gate (and uses for its edge logging, so z->heat_blocked itself
             * is still written only there). */
            bool heater_zone_applies_relay = !zone_on_off[zi] && !z->monitor_only;
            bool heat_blocked_for_guards = z->heat_blocked;
            if (heater_zone_applies_relay) {
                uint32_t blocked_sources_pre = 0;
                heat_blocked_for_guards = relay_authority_zone_blocked(s_exec.safety, zi, &blocked_sources_pre);
            }

            /* Guards 1/2/3/7 all gate their multi-tick accumulation windows
             * on commanded_duty (thermal_guard.c), and this used to be fed
             * z->relay_commanded_on -- the POST-PWM, POST-load-cap relay
             * state apply_relay() just set a few lines up. heater_output_
             * duty() (heater_output.c) time-proportions any duty strictly
             * between 0 and 1 across its own window (HEATER_DEFAULT_WINDOW_
             * MS, 60s default), so relay_commanded_on drops to false on
             * every off-pulse of that PWM cycle -- and EVERY ONE of these
             * four windows resets on that same transition (thermal_guard.c:
             * guard 1/2 reset when commanded_duty < progress_duty_min,
             * guard 3 needs a CONTIGUOUS duty==0 run and resets the instant
             * duty is nonzero again, guard 7 needs a CONTIGUOUS duty>0 run
             * and resets the instant duty drops to 0). None of guard 1's
             * 300s, guard 2's 120s, guard 3's 120s or guard 7's 600s window
             * can ever complete at any duty strictly between 0 and 1 -- at
             * duty 0.6 the longest contiguous armed run is 36s. A frozen
             * thermocouple during a partial-duty firing was never caught.
             *
             * Fixed the same way autotune_engine.c's identical defect was:
             * feed the guards the INTENDED duty (z->duty, decided in this
             * tick's own "pass 1" above, before load-cap/PWM/authority ever
             * touch it), not the instantaneous post-PWM relay state. No
             * guard constant changes -- the existing windows are fine once
             * they can actually accumulate.
             *
             * Two things intentionally do NOT feed through as "intended,
             * heat commanded" here, each a deliberate choice (both ways
             * have a real argument, so both are spelled out rather than
             * assumed):
             *
             *   LOAD CAP (this tick's want_relay_on[zi] possibly forced
             *   false by the cap loop just above, z->duty left untouched):
             *   still reported as z->duty, NOT zeroed. Treated as the same
             *   kind of scheduling detail PWM chopping is -- deferred_on_ms
             *   is a genuine, self-correcting promise that this zone gets
             *   its owed on-time back, so a HEALTHY load-cap-throttled zone
             *   should still show real rise across guard 1's window (it is
             *   getting real heat, just multiplexed with other zones) and
             *   should not read as "not commanded" just because this
             *   PARTICULAR tick's relay stayed open for a sibling zone
             *   instead. The alternative (zero whenever deferred) would
             *   recreate this exact defect under a different name: a zone
             *   cycling in and out of load-cap deferral resets these
             *   windows on THAT transition instead of PWM's. The remaining
             *   risk -- a zone so persistently starved by the cap that it
             *   never gets enough real on-time to keep up with rate_cfg --
             *   is judged the CORRECT case for guard 1 to eventually catch
             *   and escalate, not silently swallow: that zone is genuinely
             *   not being heated adequately, whatever the reason.
             *   (Owner 2026-12-15, guard 1 rule (d): a load-capped zone that
             *   still climbs >= 0.2 C/min on neighbour heat, with its duty
             *   >= 0.95 over the whole guard window, is now relieved too.)
             *
             *   AUTHORITY/INTERLOCK BLOCK (relay_authority_zone_blocked(),
             *   surfaced here as z->heat_blocked): reported as ZERO whenever
             *   z->heat_blocked reads true, want_relay_on[zi] or not.
             *   z->heat_blocked is now refreshed by apply_relay() on EVERY
             *   tick (see that function's own comment) -- an earlier version
             *   of this fix gated the zero on want_relay_on[zi] too, on the
             *   theory that heat_blocked was only fresh when want_on was
             *   true; that theory, and the gate built on it, were WRONG (a
             *   review caught it as a regression: it broke guard 3 during a
             *   real authority block by re-introducing an alternating
             *   zero/nonzero pattern at the PWM period -- see apply_relay()
             *   and profile_executor_guard_commanded_duty()'s own comments
             *   for the full account). Unlike the load cap, a block is a
             *   DETERMINISTIC, ALREADY-REPORTED fact -- the safety link down,
             *   or an earlier guard trip's own latch -- and re-deriving the
             *   same fact through guard 1/2's noisier "no rise despite
             *   commanded heat" statistics would only produce a redundant,
             *   less specific alarm (or, for a global block, one on EVERY
             *   active zone at once) on top of the real one relay_authority_
             *   on_blocked()/the per-zone latch already surfaced. Guard 3
             *   (welded contact) correctly reads this zone as duty==0 either
             *   way -- the relay genuinely is open -- and guard 7 (frozen
             *   sensor) correctly goes inert, since "is the process
             *   responding to commanded heat" is not a meaningful question
             *   while no heat is being commanded at all.
             *
             * (autotune_engine.c's own copy of this reasoning has a
             * corrected note on relay_authority_zone_blocked() not feeding
             * back into that file's duty -- see that file's comment; that
             * file's guard wiring is unchanged by this pass.) */
            float commanded_duty_for_guards = profile_executor_guard_commanded_duty(heat_blocked_for_guards, z->duty);

            /* Guard 1's "climbing" rise requirement (thermal_guard.c: delta
             * >= rate_cfg * elapsed_min whenever error > progress_band_c) is
             * a FIXED absolute rate with no knowledge of what rate is
             * actually being commanded. Review defect 2: this whole PWM fix
             * widened guard 1's real window from "can only ever complete at
             * duty==1.0" to "completes at any duty >= progress_duty_min
             * (0.5)" -- i.e. most of a real firing -- and a perfectly
             * healthy zone tracking a modest ramp (20 C/hr = 0.33 C/min is
             * routine: candling, quartz inversion, thick ware, a large
             * kiln's own thermal lag) legitimately lags more than
             * progress_band_c behind a setpoint that is ITSELF only moving
             * that fast. Demanding rate_cfg's full 0.5 C/min (30 C/hr) rise
             * from such a zone is demanding it outrun the setpoint it is
             * chasing -- guaranteed to false-trip at 300s, and under the
             * load cap (every zone forced to a high duty, lagging further,
             * rising at roughly a fair share of the commanded rate) able to
             * trip EVERY zone in the same window at once, not a cascade.
             *
             * Fix: cap the expected rate at the commanded ramp's own rate
             * (s_exec.target_rate_c_per_s, set a few hundred lines up --
             * "Only claimed while the ramp still has distance left to run",
             * explicitly 0.0f during a dwell/step-segment/ramp-lock tick) --
             * min(configured rate_cfg, |commanded ramp rate|) -- rather than
             * changing rate_cfg's own stored value (a per-zone config field
             * read elsewhere) or thermal_guard.c's guard 1 math itself (no
             * guard constant needs to change, same as the duty fix above).
             * Deliberately NOT applied during a dwell (target_rate_c_per_s
             * is exactly 0.0f then, which would demand zero rise forever,
             * i.e. disarm guard 1 completely for a lagging dwell -- the
             * ORIGINAL "must actively catch up" case this guard exists for
             * and must not be softened): the cap only ever narrows the
             * requirement while a ramp is genuinely in progress, and is a
             * per-tick LOCAL override of a copy of z->guard_cfg -- the
             * zone's own stored guard_cfg.sanity_rate_c_per_min (read
             * elsewhere) is never mutated. */
            thermal_guard_cfg_t guard_cfg_this_tick = z->guard_cfg;
            /* Review fix (2026-09-04) on top of d800a60's per-zone approach-
             * rate cap: the rate handed to profile_executor_guard_sanity_
             * rate() must describe the SAME setpoint that .setpoint_c below
             * carries (zone_commanded_setpoint_c(), this zone's own capped
             * value), not the shared schedule's rate -- otherwise guard 1
             * demands a rise faster than this zone's own setpoint moves,
             * exactly the false trip that cap was written to prevent. An
             * uncapped zone reads a 0 cap and gets s_exec.target_rate_c_per_s
             * verbatim, bit-identical to before. See profile_executor_guard_
             * zone_ramp_rate()'s own doc comment. */
            float guard_cap_c_per_hr = 0.0f;
            (void)zones_config_get_approach_rate_cap_c_per_hr(zi, &guard_cap_c_per_hr);
            float guard_zone_rate_c_per_s = profile_executor_guard_zone_ramp_rate(
                s_exec.target_rate_c_per_s, guard_cap_c_per_hr,
                z->effective_target_c != s_exec.target_c);
            /* EA C4: with a stretch driving target_rate_c_per_s (uncapped zone)
             * that rate is the lagging zone's own achieved rate, so it must not
             * narrow guard 1 (docs/ELEMENT_AGING_PLAN.md F5). */
            guard_cfg_this_tick.sanity_rate_c_per_min = profile_executor_guard_sanity_rate_ex(
                z->guard_cfg.sanity_rate_c_per_min, guard_zone_rate_c_per_s,
                stretched_this_tick && !(guard_cap_c_per_hr > 0.0f));
            /* EA C1 (docs/ELEMENT_AGING_PLAN.md F1): guard 4's band tracks the
             * ramp lock band so a held lock cannot trip DRIFT. Local copy only;
             * independent of the stretch setting. */
            exec_guard_wire_t wire;
            exec_guard_wire(&s_exec, zi, ramp_assist_on, arrival_waiting_this_tick, stretched_this_tick, (float)EXEC_RAMP_LOCK_BAND_C(zi),
                            z->actual_c, raw_c[zi], &wire);
            guard_cfg_this_tick.drift_hysteresis_c = profile_executor_guard_drift_band_c(
                z->guard_cfg.drift_hysteresis_c, EXEC_RAMP_LOCK_BAND_C(zi), z->actual_c, raw_c[zi],
                wire.drift_extend);
            guard_cfg_this_tick.drift_below_hysteresis_c = wire.drift_below_c;
            /* 2026-09-10 fix (docs/audits/esp_panic_after_zone0_guard_trip_
             * 2026-09-10.md): guard 1's climbing window must never be
             * shorter than this zone's own dead_time_s+tau_s -- see
             * thermal_guard_derive_climb_window_floor_s()'s comment. z->ff_*
             * are already this zone's validated model (zone_load_model()
             * above this tick loop; ff_enabled false means no trustworthy
             * model, in which case this passes model_valid=false and the
             * derivation returns 0.0f -- "don't touch window_s", identical
             * to before this field existed). Computed fresh every tick, on
             * the same per-tick local copy as sanity_rate_c_per_min above,
             * never written back to the zone's persisted guard_cfg. */
            guard_cfg_this_tick.climb_window_floor_s = exec_guard_climb_floor_s(&s_exec, zi);

            const bool g1_defer_arrival = ramp_assist_on && arrival_g1_defer_tick(z, wire.g1_defer_wait, dt_s);
            const bool g1_defer_rule = weak_release_g1_defer_tick(&s_exec, zi, dt_s); /* evaluated every tick, never short-circuited: its count advances during an arrival deferral too */
            const bool g1_defer_this_tick = g1_defer_arrival || g1_defer_rule;

            thermal_guard_input_t gin = {
                .sensor_ok = sensor_ok[zi],
                .measurement_c = raw_c[zi], /* RAW -- a calibration offset must not hide an out-of-range sensor */
                .cal_offset_c = (isfinite(z->actual_cal_c) && isfinite(raw_c[zi])) ? z->actual_cal_c - raw_c[zi] : 0.0f, /* guard 2 overshoot exemption only */
                .lead_c = z->tc_lag_corr_c, /* sheath lead; 0 without a tube -- see thermal_guard_input_t */
                /* PID_EXPANSION_PLAN.md sec 3.6d / PER_ZONE_TARGET_DESIGN_
                 * STUDY.md section 2.4: this zone's OWN commanded setpoint
                 * (rate-limited toward the shared s_exec.target_c by this
                 * zone's approach_rate_cap_c_per_hr, computed a few hundred
                 * lines up), not the shared destination directly -- an
                 * uncapped zone (the default) has effective_target_c ==
                 * s_exec.target_c always, so this is bit-identical to the
                 * previous `.setpoint_c = s_exec.target_c` for every zone
                 * before this field existed. A capped zone's guard now sees
                 * what it is actually being asked to do THIS tick, avoiding
                 * this repo's own "fake setpoint" bug class
                 * (project_autotune_feeds_fake_setpoint.md) rather than
                 * reproducing it for the new mechanism. */
                .setpoint_c = zone_commanded_setpoint_c(z, zi), /* WP6a: guards 1, 2 (overshoot exemption), 4 on the own (trimmed) setpoint */
                .commanded_duty = commanded_duty_for_guards,
                .duty_rail = profile_executor_guard_duty_rail(zi), /* G12: guards 1/2 judge only at this zone's own rail */
                /* EA C7: slow-climb floor only with stretch on and the lock held
                 * or a stretch active (thermal_guard.c adds duty/temperature gates). */
                .finish_short = wire.finish_short,
                .g4_no_relief = exec_g4_no_relief(s_exec.dwelling, s_exec.ramp_lock_lagging_mask, zi, arrival_waiting_this_tick), /* g4below: no relief while the hold timer waits on this zone without a bounded wait */
                .g1_defer = g1_defer_this_tick, /* arrival wait, or weaktop: the laggard the rule manages is not a heating failure */
                .sp_cooling = exec_guard_sp_cooling(&s_exec, z), /* WT-COOL-G12: programmed cool, no back-off offset, not an autotune run */
                .g2_ramp_defer = !s_exec.dwelling, /* E3z-G2b: guard 2's second window defers outside the band only while ramping */
                .slow_climb_ok = wire.slow_climb_ok,
                .dt_s = dt_s,
                /* SR-10: positive duty rendered as relay OFF for the whole
                 * window (below the minimum on-time) still arms guard 3. */
                .reading_held = z->tc_held, /* tcdrop L5 */
                .relay_held_off = heater_zone_applies_relay && !heat_blocked_for_guards && z->duty > 0.0f &&
                                  z->heater_state.window_started && z->heater_state.on_ms_this_window == 0 &&
                                  !z->heater_state.relay_on,
                /* Guard 8 (TODO.md 6A.3/6A.5): this tick's whole-bus snapshot,
                 * raw and un-averaged, so a zone can be compared against its
                 * neighbours in the same chamber. Costs nothing extra -- the
                 * arrays were already filled at the top of this tick. The
                 * guard is inert unless the zone also has a configured
                 * cross_zone_max_delta_c, which is not set by default. */
                .peer_c = raw_c,
                .peer_ok = peer_ok,
                .peer_count = MAX31856_CHANNEL_COUNT,
                .peer_index_self = zi,
                /* docs/ON_OFF_ZONE.md sec 1: guards 1/2/3/4/9 disabled
                 * for an on/off zone (thermal_guard.c gates each block on
                 * this), guards 5/6/7/8 unaffected. peer_is_on_off excludes
                 * every on/off zone from the OTHER side of guard 9 too, for
                 * every zone's tick, not only an on/off zone's own. */
                .peer_is_on_off = zone_guard_exempt,
                .on_off_zone = zone_guard_exempt[zi],
            };
            exec_g1_probe_inputs(z, zi, heat_blocked_for_guards, &gin); /* G1QUICK-M4: guard 1's below-rail inputs, host-tested */
            /* g3lag: guard 3 context (response time, coupled-zone duty, CT evidence). */
            guard3_fill_input(&gin, zi, raw_c[zi], dt_s, zone_guard_exempt);
            /* rtct: forced CT window for a ride-through zone (no per-zone CT evidence = no window, nothing changes) */
            (void)ridethru_window_apply(z, zones_config_zone_is_tc_less_onoff(zi), s_exec.state == PROFILE_EXEC_RUNNING, s_exec.state == PROFILE_EXEC_PAUSED, heat_blocked_for_guards, &gin, &want_relay_on[zi],
                                        relay_on_before_tick[zi], cycles_before_tick[zi]);
            tcstep_tick(zi, raw_c, sensor_ok, dt_s); /* tcstep: persisting reading-step notice, advice only */
            dropmark_tick(zi, raw_c, sensor_ok, dt_s); /* G4SAG M4: a sudden fall that did not come back marks the zone: no put-off ending */
            if (ridethru_maxtemp_tick(zi, raw_c[zi], sensor_ok[zi])) {
                run_faulted_this_tick = true; /* decision 71 MED-5 */
            }
            /* A TC-less on/off zone (thermo_mask 0) has no reading to validate: guard 6 would
             * trip SENSOR_INVALID and fault the whole firing. Skip every guard for it. */
            if (ridethru_guards_run(z, zones_config_zone_is_tc_less_onoff(zi)) && /* decision 71: a ride-through zone's guards need its dead TC */
                thermal_guard_tick(&z->guard_state, &guard_cfg_this_tick, &gin)) {
                nocur_note_trip(zi, &z->guard_state);
                if (g4follow_try(zi, &z->guard_state)) {
                    /* g4follow: the zone follows a peer, the guard latch is cleared, the firing carries on */
                } else
                if (finish_short_drift_end(zi, &z->guard_state) || finish_short_g1_end(zi, &z->guard_state, gin.ct_evidence, gin.measurement_c, gin.lead_c) ||
                    finish_short_plateau_end(zi, &z->guard_state, gin.ct_evidence, gin.measurement_c) || finish_short_glaze_end(zi, &z->guard_state, gin.ct_evidence, gin.measurement_c)) {
                    run_faulted_this_tick = true; /* finshort: ends the loop and the tick like a trip does, but the run ends DONE (see the breadcrumb below) */
                } else if (leadback_deferred_take()) {
                    /* LEADBACK round 3: a finish-short verdict was deferred (the lead back-off withheld heat from a zone under its setpoint): the trip is cleared, the back-off is latched off, the firing carries on */
                } else if (escalate_guard_trip(zi, z->guard_state.reason, z->guard_state.detail)) {
                    run_faulted_this_tick = true;
                }
            } else if (ridethru_ct_guard_tick(z, zones_config_zone_is_tc_less_onoff(zi), &gin)) {
                /* g3gate: a ride-through zone's relay still switches, so guard 3's CT path (current with the relay off) still runs and can trip */
                if (escalate_guard_trip(zi, z->guard_state.reason, z->guard_state.detail)) {
                    run_faulted_this_tick = true;
                }
            }

            if (z->guard_state.g1_probe_new) { /* G1QUICK-M4: once per probe start */
                z->guard_state.g1_probe_new = false;
                ESP_LOGW(PE_TAG, "zone %u slow below full power, checking at full power", (unsigned)zi + 1u);
            }
            if (heater_zone_applies_relay && !z->faulted && !run_faulted_this_tick) {
                apply_relay(zi, want_relay_on[zi]);
                if (z->heat_blocked) {
                    z->relay_denied_reason = PROFILE_EXEC_RELAY_DENIED_AUTHORITY;
                }
                profile_executor_account_relay_starvation(z, dt_s);
            }

            /* docs/ON_OFF_ZONE.md sec 3/4/6/8 -- WIRED. Computes this
             * tick's verdict for an on/off zone through the pure on_off_
             * trigger_decide() core, gates it through the actuation-layer
             * min_on_s/min_off_s hold (profile_executor_on_off_actuation_
             * gate(), independent state -- sec "requirement 4"), applies the
             * cap suppression this loop's relays_on_count is tracking, and
             * finally calls apply_relay() -- the SAME chokepoint a heater
             * uses, same claimed_relay_mask/relay_authority_zone_blocked()/
             * kiln_io_owner path, no new relay write path (plan sec 6's
             * non-negotiable). UNEXERCISED ON HARDWARE per this task's
             * instructions -- no on/off zone has been bench-tested with this
             * path live; every zone remains ZONE_TYPE_HEATER (0) until a UI
             * (plan step 6, elsewhere) can type one, so this is inert on
             * every board today exactly like step 7's report-only version
             * was, EXCEPT that from here on the code path is the real,
             * production actuation path a host test can drive end to end. */
            if (zone_on_off[zi]) {
                bool failsafe_on;
                zones_config_get_failsafe_state(zi, &failsafe_on);
                uint16_t min_on_s = 30, min_off_s = 30;
                zones_config_get_min_on_s(zi, &min_on_s);
                zones_config_get_min_off_s(zi, &min_off_s);
                float hyst_c = 2.0f;
                zones_config_get_hyst_c(zi, &hyst_c);
                /* Refreshed HERE, directly, rather than by reading z->
                 * heat_blocked: for a heater zone heat_blocked is already
                 * fresh by this point in the tick because apply_relay() ran
                 * for it earlier in this same loop iteration (line above).
                 * An on/off zone's apply_relay() call happens LATER, below
                 * -- deliberately, because it needs this tick's own verdict
                 * as its want_on argument -- so z->heat_blocked here would
                 * still be LAST tick's answer. relay_authority_zone_
                 * blocked() is a pure query (owners/relay_authority.c) with
                 * no side effect on the latch/mask state, so calling it a
                 * second time this tick (apply_relay() below calls it again
                 * to actually gate its write) is free and cannot desync
                 * anything -- it is asking the same authority module the
                 * same question twice in one tick, not maintaining two
                 * copies of an answer. */
                uint32_t authority_sources_now = 0;
                bool authority_blocked_now = relay_authority_zone_blocked(s_exec.safety, zi, &authority_sources_now);
                (void)authority_sources_now;
                /* Look up this (zone, current segment)'s stored rule, if
                 * any -- profile_t is sparse (PROFILE_MAX_ON_OFF_RULES
                 * entries, each self-keyed by segment_index/zone_index), so
                 * this is a linear scan of at most 8 entries, once per
                 * on/off zone per tick. No match, OR a match with enable==0
                 * (a profile author disabled the rule without deleting it),
                 * both mean "no rule for this segment" -- precedence level
                 * 6. temp_source == 2 (named zone's TC)/3 (executor
                 * setpoint) are reserved encoding (profiles_types.h) not
                 * yet resolved here; a rule using either axis is treated as
                 * temp_cmp NONE (its temperature axis drops out of the AND
                 * as a tautology) until a later step resolves them -- never
                 * silently mis-evaluated against the wrong reading. */
                /* Rule lookup, direction/phase/run-state facts, the dead-sensor
                 * fail-safe and the AND of every run-ending path are all in the
                 * shared builder (profile_executor_relay_io.c), the same one the
                 * aux path uses, so the two producers cannot drift. */
                bool bypass_hold = false;
                on_off_trigger_input_t oin = profile_executor_zone_on_off_input(
                    zi, failsafe_on, min_on_s, min_off_s, hyst_c, authority_blocked_now,
                    stretched_this_tick, dt_s, &bypass_hold);
                /* Requirement 4: the actuation layer enforces min_on_s/
                 * min_off_s AGAIN, independent of on_off_trigger_decide()'s
                 * own hold timer, so a decision-core bug cannot chatter the
                 * physical relay. bypass_hold mirrors on_off_trigger_
                 * decide()'s own precedence levels 1-3 exactly (run_ending_
                 * failsafe, guard_5_6_tripped_now, !run_running_now) -- a
                 * safety-relevant transition is never held at THIS layer
                 * either, matching plan sec 3's "[the hold] sits... below
                 * the safety levels so safety is never delayed by it." Cap
                 * suppression (sec 6, on/off zones LAST) is applied inside
                 * the same call -- see profile_executor_on_off_zone_tick()'s
                 * header comment for why this whole chain is one production
                 * function rather than inline code here. */
                /* Captured BEFORE the tick call: both on_off_trigger_decide()
                 * (inside profile_executor_on_off_zone_tick(), via
                 * z->on_off_trigger_state) and the actuation-gate hold
                 * mutate their state in place, so this is the only chance to
                 * see the "before" side of either transition. prev_decided_on
                 * also doubles as axis_temp()'s on_ref for the diagnostic
                 * mirror above -- the hysteresis memory is the state from
                 * BEFORE this tick's call, same as the real decision core
                 * uses. */
                bool prev_decided_on = z->on_off_trigger_state.commanded_on;
                bool prev_actuated_on = z->on_off_actuated_on;
                /* The hold accumulator BEFORE the gate mutates it -- the
                 * only place the previous state's real held duration is
                 * still readable (2026-09-09, opus review defect C2: the
                 * trace used to read this back after the tick, when the
                 * gate has already reset it to dt_s on any transition, so
                 * every RELAY line printed held_prior_s=1.0). */
                float prev_actuated_held_s = z->on_off_actuated_held_s;
                on_off_zone_tick_result_t tick_result = profile_executor_on_off_zone_tick(
                    &z->on_off_trigger_state, &z->on_off_actuated_on, &z->on_off_actuated_held_s,
                    &oin, bypass_hold, relays_on_count, on_off_cap);
                bool actuated_on = tick_result.actuated_on;
                bool decided_on = z->on_off_trigger_state.commanded_on;

                /* UART trace for the owner's bench-readiness decision
                 * (docs/audits/on_off_zone_bench_readiness_2026-09-08.md's
                 * reading guide has the annotated walkthrough) -- pulled out
                 * to profile_executor_relay_io.c so a host test can call it
                 * directly, the same reason profile_executor_on_off_
                 * actuation_gate() itself is a separate function rather than
                 * inline code here. See that function's own header comment
                 * for the volume budget and edge-trigger reasoning. */
                profile_executor_on_off_log_transition(zi, &oin, prev_decided_on, decided_on,
                                                        prev_actuated_on, actuated_on,
                                                        prev_actuated_held_s, z->on_off_actuated_held_s,
                                                        min_on_s, min_off_s, bypass_hold,
                                                        tick_result.cap_denied);
                if (tick_result.cap_denied) {
                    ESP_LOGW(PE_TAG, "zone %u (on/off) denied its relay this tick: "
                                  "max_simultaneous_relays (%u) already reached by other zones -- "
                                  "on/off zones are always suppressed last, denial is not deferred",
                             zi, (unsigned)on_off_cap);
                }
                if (actuated_on) {
                    relays_on_count++;
                }

                /* Requirement 5: relay-cycles accounting. On/off zones never
                 * run heater_output_bangbang()/heater_output_duty() (pass 1
                 * skips an on/off zone before its control-mode switch --
                 * this was NOT true before the HP-02 fix, when an on/off
                 * zone whose control_mode was still PID ran the whole PWM
                 * chain and both this mirror and heater_output.c advanced
                 * the same counter), so z->heater_state.cycle_count is otherwise NEVER touched
                 * for an on/off zone and its switch count would stay zero for a whole
                 * firing regardless of how often its relay actually
                 * switched (relay wear itself is counted by the recorder in kiln_io.c, RELAYREC).
                 * Mirrored from heater_output.c's own note_
                 * transition() (same struct, same counter, same "count any
                 * transition" rule) so the dashboard's switch count and the guards that read it see
                 * it, with no separate on/off code path to drift from the heater one. */
                if (actuated_on != z->heater_state.relay_on) {
                    z->heater_state.cycle_count++;
                    z->heater_state.relay_on = actuated_on;
                }

                apply_relay(zi, actuated_on);
                /* HP-02 observability: name WHY an on/off zone's relay is off
                 * this tick, precedence highest first -- the authority block
                 * and the cap are things an operator can act on now; "no rule
                 * for this segment" is the plan's rule 6 and is expected for
                 * a segment the author left the zone out of, but a whole run
                 * of it (see profile_executor_run.c's start-time refusal) was
                 * exactly the bench symptom. */
                if (!actuated_on) {
                    if (z->heat_blocked) {
                        z->relay_denied_reason = PROFILE_EXEC_RELAY_DENIED_AUTHORITY;
                    } else if (tick_result.cap_denied) {
                        z->relay_denied_reason = PROFILE_EXEC_RELAY_DENIED_LOAD_CAP;
                    } else if (!oin.rule.enable) {
                        z->relay_denied_reason = PROFILE_EXEC_RELAY_DENIED_ON_OFF_NO_RULE;
                    }
                }
                /* relay_starved_s is a duty-vs-relay disagreement counter and
                 * an on/off zone reports duty 0, so it stays 0 here by
                 * construction; the call keeps the two paths symmetric. */
                profile_executor_account_relay_starvation(z, dt_s);
            }

            /* E3h: delivered on-time (after min-on, load cap, authority), counted once per active tick. */
            if (s_exec.at_run && z->active && !z->faulted && z->relay_commanded_on &&
                s_exec.at_on_ticks[zi] < UINT16_MAX) {
                s_exec.at_on_ticks[zi]++;
            }

        }

        if (!run_faulted_this_tick && leadback_exec_tick(sensor_ok, zone_guard_exempt, dt_s)) {
            run_faulted_this_tick = true; /* LEADBACK review: the released kiln did not answer, or runs on too long: finished short */
        }
        if (!run_faulted_this_tick && stallend_exec_tick(sensor_ok, zone_guard_exempt, dt_s)) {
            run_faulted_this_tick = true; /* STALLEND: ends the tick like a finished-short guard end does (breadcrumb below) */
        }
        tcnoise_tick_all(raw_c, sensor_ok, dt_s); /* TCNOISE: reading follows the zone's own heater, advice only (also in an autotune run) */

        /* Spare-relay WP-3: aux outputs, evaluated after every zone has
         * claimed its load-cap slot (aux is suppressed last, like an on/off
         * zone) and before the sweep so the sweep judges the state this tick
         * actually left. Skipped if this tick already ended the run -- the
         * terminal transition has turned every aux OFF. */
        if (s_exec.state == PROFILE_EXEC_RUNNING) {
            profile_executor_aux_tick_pico(dt_s, stretched_this_tick, relays_on_count, on_off_cap, pre_lock_pico_tripped);
        }

        /* --- Unowned-relay sweep (TODO.md 6A.7) -----------------------------
         * Last of the tick's relay-OFF work, deliberately (only the gated ON retry below runs after it): it must
         * judge the relay state this tick actually left behind, including a
         * guard trip's force-off above that reported an error. Running it
         * before the apply pass would have it clearing contacts the same tick
         * is about to re-command, i.e. chattering the relay it is supposed to
         * be protecting. RUNNING-only for now: the other states force
         * everything off through masks they can still name, and an IDLE
         * executor has no business second-guessing a relay an operator turned
         * on manually after a firing ended. */
        sweep_unowned_relays();

        /* --- History sample (TODO.md section 0 / 6A.9), ALL active zones,
         * one per 30s (2026-09-01: was a single representative zone -- see
         * profile_executor.h's doc comment on profile_history_entry_t for
         * why, and why every zone here now, not just the run's lowest-
         * indexed one. That old gate on "is the ONE representative zone
         * still active" also silently stopped sampling every OTHER zone the
         * moment that one zone alone dropped to a per-zone fault, even while
         * the rest of the run kept going -- gating on "is any zone active"
         * instead fixes that too. s_exec.history is NULL if the PSRAM
         * allocation in profile_executor_run() failed; skip rather than
         * fault the run over losing the graph. ---------------------------- */
        bool any_zone_active_for_history = false;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (s_exec.zones[zi].active) { any_zone_active_for_history = true; break; }
        }
        if (s_exec.history != NULL && !run_faulted_this_tick && any_zone_active_for_history &&
            ticks_to_s(now - s_exec.history_last_sample_tick) >= HISTORY_SAMPLE_PERIOD_S) {
            s_exec.history_last_sample_tick = now;
            float actual_c[MAX31856_CHANNEL_COUNT];
            float lead_c[MAX31856_CHANNEL_COUNT];
            float duty[MAX31856_CHANNEL_COUNT];
            uint8_t guard[MAX31856_CHANNEL_COUNT];
            uint8_t inactive_mask = 0;
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
                zone_runtime_t *hz = &s_exec.zones[zi];
                if (!hz->active) {
                    inactive_mask |= (uint8_t)(1u << zi);
                    continue;
                }
                history_sample_zone(hz, &actual_c[zi], &lead_c[zi]);
                duty[zi] = hz->duty;
                guard[zi] = (uint8_t)hz->guard_state.reason;
            }
            history_slot_t *slot = &s_exec.history[s_exec.history_head];
            history_pack(slot, ticks_to_s(now - s_exec.history_run_start_tick), s_exec.target_c,
                        actual_c, lead_c, duty, guard, inactive_mask);
            s_exec.history_head = (uint16_t)((s_exec.history_head + 1u) % HISTORY_MAX_SAMPLES);
            if (s_exec.history_count < HISTORY_MAX_SAMPLES) {
                s_exec.history_count++;
            }
            /* FD-02: durable trace, 1 sample/min, RAM-only append (flash flush happens after the lock). */
            _Static_assert(MAX31856_CHANNEL_COUNT == FT_ZONES, "firing_trace zone count");
            {
                time_t ft_now = time(NULL);
                for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) { /* inactive zones: NaN, not stack garbage */
                    if (inactive_mask & (1u << zi)) { actual_c[zi] = NAN; lead_c[zi] = NAN; duty[zi] = NAN; }
                    /* FY-06: a monitor-only zone (relay-less HEATER) is never commanded: blank duty, not 0.0 */
                    else if (s_exec.zones[zi].monitor_only) { duty[zi] = NAN; }
                }
                if (!s_exec.at_run) { /* E3g (Q16): the all-zones trace is E3n's */
                firing_trace_note((uint32_t)s_exec.history_run_start_tick, ticks_to_s(now),
                                  (ft_now >= (time_t)1577836800) ? (uint32_t)ft_now : 0u, s_exec.target_c,
                                  actual_c, lead_c, duty, s_exec.segment_index);
                }
            }
        }

        /* --- Reboot breadcrumb (TODO.md 6A.3) -------------------------------
         * Captured under the lock, written outside it, same as the
         * relay_cycles persist below: the lock also serves
         * profile_executor_get_status(), which the dashboard polls every 2 s.
         * There is no reason to make a status request wait behind an erase. */
        /* ROADMAP.md M15 "Mode-state sprawl" -- see profile_executor_
         * internal.h's own doc comment on exec_mode_state_check() for why
         * this is the one real call site that checks it, and why plain
         * assert() rather than a project convention (none exists) on the
         * non-ESP_PLATFORM side. Placed here: every field the check reads
         * is final for this tick, and it must run before the lock is
         * released.
         *
         * Owner decision 2026-09-24 (docs/audits/profile_executor_panic_2026-09-24.md):
         * the hard assert() used to reboot the board in production the one
         * time it fired live. On a real target build (ESP_PLATFORM defined
         * -- this repo's only host/target discriminator, see
         * security_backend_placeholder.c) a violation now forces FAULTED
         * with heaters off and the task loop continues; it never reboots.
         * Host tests and any non-ESP_PLATFORM (debug) build keep the hard
         * assert so a violation is still caught loudly there. */
        {
            char mode_violation[160];
            uint32_t mode_violations = exec_mode_state_check(mode_violation, sizeof(mode_violation));
#if defined(ESP_PLATFORM)
            if (exec_handle_mode_state_violation(mode_violations, mode_violation)) {
                run_faulted_this_tick = true; /* record the FAULTED breadcrumb, same as a guard trip */
            }
#else
            assert(mode_violations == 0 && "exec_mode_state_check found a mode-state violation -- see the ESP_LOGE just above for which rule");
#endif
            (void)mode_violation; /* only read by assert()'s message above on a debug build, or by
                                    * exec_handle_mode_state_violation() on ESP_PLATFORM */
        }

        /* F5HOLDERFX2 LOW-1: retry gate-dropped relay ONs last -- after segment stepping, the zone loop, the
         * thermal guards, the aux tick and the mode-state check -- so a guard trip this tick never
         * has an ON write after it. Still gated on RUNNING (a trip/abort already forced everything off). */
        if (s_exec.state == PROFILE_EXEC_RUNNING && !run_faulted_this_tick) {
            /* F5HOLDERFX3 LOW-2: re-sample the Pico state under the lock, right before the write. */
            bool retry_pico_tripped = pre_lock_pico_tripped;
            if (s_exec.safety) {
                safety_link_status_t retry_st;
                if (safety_link_get_status(s_exec.safety, &retry_st) == ESP_OK) {
                    retry_pico_tripped = retry_pico_tripped || relay_authority_pico_tripped(&retry_st);
                }
            }
            io_segs_retry_on(retry_pico_tripped);
        }

        run_snapshot_buf_t tick_snap;
        capture_run_snapshot(&tick_snap);
        bool faulted_now = run_faulted_this_tick;
        const bool done_now = s_exec.state == PROFILE_EXEC_DONE; /* read under the lock (a finshort end is DONE, not faulted) */
        xSemaphoreGive(s_exec.lock);
        firing_trace_service(); /* FD-02: non-blocking post of a due flush, outside the lock */

        /* Rate-limited internally (at most one NVS write per 10 min, and only
         * if something changed) -- see relay_cycles.h's flash-wear note.
         *
         * Called AFTER s_exec.lock is released, never under it: a due
         * persist dispatches to the flash worker (persist_snapshot_now() ->
         * uart_bridge_ext_run_on_flash_worker(), which takes s_bx_lock and
         * waits for the worker). Holding s_exec.lock across that wait
         * deadlocked against any worker job that itself takes s_exec.lock --
         * PROFILES DELETE's profile_executor_get_active_id() on the worker, or
         * a save section holding the worker reservation (cfg_save_lock.h) that
         * reads the executor. Lock order is s_bx_lock -> s_exec.lock; see
         * docs/audits/CFG_STORE_SAVE_RACE_2026-10-09.md, "Save mutex vs. flash
         * worker". Nothing here reads executor state, so the move changes only
         * which lock the persist runs under.
         * Also docs/audits/FLASH_WORKER_LOCK_INVERSION_AUDIT_2026-10-09.md F1. */
        relay_cycles_maybe_persist();

        if (faulted_now) {
            /* Ended badly, but ENDED -- the distinction the operator needs is
             * "did it stop on its own terms", and a guard trip did. The
             * guard number and reason ride along so the next boot can say
             * why without the log. */
            exec_run_state_note(done_now ? RUN_STATE_PHASE_DONE : RUN_STATE_PHASE_FAULTED, &tick_snap.snap); /* finshort ends DONE */
        } else if (segment_changed) {
            exec_run_state_note(RUN_STATE_PHASE_RUNNING, &tick_snap.snap);
        } else {
            /* Rate-limited internally to one write per
             * RUN_STATE_REFRESH_INTERVAL_S -- see run_state.c's flash-wear
             * arithmetic. Cheap to call every tick. */
            exec_run_state_note_progress(&tick_snap.snap);
        }
    }
}

/* RELAYREC: the wear save of a tick with no firing. Idle: only on change and at most every 2 h (owner rule). While an autotune
 * drives the relays (it switches faster than a firing) the firing interval of 10 min applies, and the end of the run saves once. The
 * flash write stays HERE, on the executor task outside its lock: the autotune and relay owner tasks never write flash. */
static EXEC_NOINLINE void exec_wear_save_idle(void)
{
    static bool s_at_was_active;         /* executor task only */
    static uint16_t s_end_save_retry_s; /* executor task only: ticks (1 s) until a failed end save is tried again, 0 = none pending */
    bool at_active = autotune_engine_is_active(); /* outside s_exec.lock, so taking the autotune lock here is the allowed order */
    if (at_active) {
        relay_cycles_maybe_persist();
    } else if (s_at_was_active || s_end_save_retry_s == 1u) {
        /* logs its own failure; a failed or busy save must not wait for the 2 h idle rule */
        s_end_save_retry_s = relay_cycles_flush() == ESP_OK ? 0u : (uint16_t)RELAY_CYCLES_PERSIST_INTERVAL_S;
    } else {
        if (s_end_save_retry_s > 1u) s_end_save_retry_s--;
        relay_cycles_maybe_persist_idle();
    }
    s_at_was_active = at_active;
}

/* STACK32: the not-RUNNING tail of an executor tick (heat-enable backstop, aux drop, run-end stats and tune, idle wear save), out of line so its
 * firing record is not part of executor_task_entry()'s frame (check_executor_task_stack_budget). Called with s_exec.lock held; releases it. */
static EXEC_NOINLINE void exec_not_running_tick_tail(bool pre_lock_pico_tripped)
{
    if (!exec_weld_end_tick(pre_lock_pico_tripped)) heat_enable_release_backstop(HEAT_ENABLE_CLAIMANT_PROFILE); /* WELD-REPORT: K4 is held up to the window at a DONE end of a checked firing */
    /* F1/F2: aux outputs drop on any safety fault even while paused
     * or idle; never assume K4 covers them (wiring varies). */
    profile_executor_aux_fault_drop(pre_lock_pico_tripped);
    /* PID_EXPANSION_PLAN.md Phase 7a: the moment a run first lands
     * in DONE or FAULTED, persist its firing stats -- this is the
     * "run completion" write, not waiting on the operator to press
     * Stop (profile_executor_halt() covers the OTHER ending, an
     * operator stop straight out of RUNNING/PAUSED that never
     * passes through here). PAUSED also lands in this branch every
     * tick and must NOT finalize -- a paused run can still resume --
     * hence the explicit state check rather than relying on
     * firing_stats_maybe_finalize()'s own (looser) IDLE-only guard. */
    bool fs_need_persist = false;
    profile_firing_run_record_t fs_rec;
    bool at_clean_run = false; /* PID_EXPANSION_PLAN.md Phase 7d: DONE only -- a FAULTED run
                                * must never become adaptive-tune training data. */
    if (s_exec.state == PROFILE_EXEC_DONE || s_exec.state == PROFILE_EXEC_FAULTED) {
        fs_need_persist = firing_stats_maybe_finalize(&fs_rec);
        at_clean_run = (s_exec.state == PROFILE_EXEC_DONE);
    }
    /* Set under the lock in the same section that built the record: profile_executor_run()
     * refuses until the run-end work below has finished with this firing's fields. */
    if (fs_need_persist) {
        s_exec.run_end_busy = true;
    }
    xSemaphoreGive(s_exec.lock);
    if (fs_need_persist) {
        firing_trace_end(); /* FD-02: final synchronous flush of this firing's trace */
        firing_stats_persist(&fs_rec);
        /* Outside s_exec.lock, same as the persist call above --
         * this can do a batch fit and an NVS write of its own (via
         * the flash worker), and must not hold the control loop's
         * lock across either. Run-end is also the safe boundary
         * that makes a mid-firing gain bump structurally
         * impossible -- see adaptive_tune.c's top comment. */
        adaptive_tune_run_end(&fs_rec, at_clean_run);
        xSemaphoreTake(s_exec.lock, portMAX_DELAY);
        s_exec.run_end_busy = false;
        xSemaphoreGive(s_exec.lock);
    }
    /* Idle/paused/done ticks too: wear from non-firing activity (autotune, current sweep and guided calibration, manual relay
     * tests, all-offs, chip repairs) is counted by the relay recorder in kiln_io.c (RELAYREC) whatever the source, and
     * persists here: outside s_exec.lock (released above), idle interval 2 h and dirty only, 10 min during an autotune. */
    exec_wear_save_idle();
}

/* ---- watchdog task (guard 9) ------------------------------------------------ */

#define WATCHDOG_LOCK_TIMEOUT_MS 1000u

/* Set by guard9_prelock_check() when it cut heat, cleared once the locked
 * bookkeeping (global_fault_source OR) has run. */
static volatile bool s_guard9_bookkeeping_pending = false;
/* Age (ms) the stale tick had when guard9_prelock_check() set the pending flag. */
static volatile uint32_t s_guard9_pending_since_ms = 0;

/* Guard 9, lock-free half (audit 2026-10-09 item 1). Reads the control task's
 * liveness tick without s_exec.lock (single 32-bit writer, volatile field;
 * it must be read before the clock, see below). On stale it
 * asserts SAFETY_FAULT_SRC_APP on the safety link (own lock) and then forces
 * relays off through kiln_io (direct SX1509 write), all without
 * s_exec.lock. Returns true when stale; *since_ms_out gets the age. */
static bool guard9_prelock_check(uint32_t *since_ms_out)
{
    /* Stamp first, clock second. The other way round, a control tick that lands between the two reads makes
     * the stamp newer than the clock, the unsigned age wraps to about 49 days and a healthy firing is faulted. */
    const TickType_t last = s_exec.last_tick_tick;
    /* The fence keeps the order for the compiler and for the other core. */
    KILN_READ_ORDER_FENCE();
    const TickType_t now = xTaskGetTickCount();
    uint32_t since_ms = ticks_to_ms(now - last);
    if (since_ms_out) *since_ms_out = since_ms;
    if (since_ms <= WATCHDOG_TICK_DEAD_MS) {
        return false;
    }
    ESP_LOGE(PE_TAG, "guard 9: control tick stale for %lums -- cutting heat before taking s_exec.lock",
             (unsigned long)since_ms);
    /* Review F2: assert the APP fault source FIRST so relay_authority blocks any
     * re-assertion of ON, then cut. kiln_io_all_relays_off() writes the SX1509
     * directly from this task (chip access is locked inside
     * sx1509_write_port_locked); it is not serialised through the owner task. */
    if (s_exec.safety) {
        safety_link_set_fault_source(s_exec.safety, SAFETY_FAULT_SRC_APP, true);
    }
    if (s_exec.io) {
        kiln_io_all_relays_off(s_exec.io);
    }
    /* io_segs_force_all_off() mutates s_exec and needs the lock; it runs in
     * the locked half. */
    if (!s_guard9_bookkeeping_pending || since_ms > s_guard9_pending_since_ms) {
        s_guard9_pending_since_ms = since_ms;
    }
    s_guard9_bookkeeping_pending = true;
    return true;
}

/* Review fix F1: folds a verdict latched by an earlier pass (whose bounded lock
 * take timed out) into this pass's fresh one, so a control task that recovers
 * before the next pass still gets the run classified (FAULTED) instead of only
 * having relays cut. Call with s_exec.lock held; consumes the pending flag. */
static bool guard9_merge_pending(bool tick_stale, uint32_t since_ms, uint32_t *since_ms_out)
{
    bool pending = s_guard9_bookkeeping_pending;
    uint32_t ms = since_ms;
    if (pending && (!tick_stale || s_guard9_pending_since_ms > ms)) {
        ms = s_guard9_pending_since_ms;
    }
    s_guard9_bookkeeping_pending = false;
    s_guard9_pending_since_ms = 0;
    if (since_ms_out) *since_ms_out = ms;
    return tick_stale || pending;
}

/* K7 MED-1: relay_state_unknown (an ON write landed and the bus then died, or
 * the chip could not be read after a failed write) means a coil may be
 * energised while the shadow says otherwise. Treat it as a fault, not as OFF:
 * retry the fail-safe all-off every watchdog period (which also repairs the
 * expander once it answers) and hold SAFETY_FAULT_SRC_APP -- which blocks
 * relay-ON everywhere -- until a verified read or all-off clears the flag.
 * Rising edge here, lock-free; the falling edge is released in the locked half
 * (relay_unknown_release_locked). */
static bool s_relay_unknown_fault_asserted = false;

/* K7 review F5: SAFETY_FAULT_SRC_APP is one link bit with several holders. The executor-side
 * holders are tracked here so the bit drops only when NO owner holds it:
 *   - guard 9 / global fault: the APP bit in s_exec.global_fault_source (plus
 *     s_guard9_bookkeeping_pending while the locked half has not run yet);
 *   - relay-unknown hold: pe_app_owner_relay_unknown() (== s_relay_unknown_fault_asserted);
 *   - foreign: APP was already asserted on the link by something this module does not track
 *     (the boot safe-state latch in main*.c); never released here.
 * clear_this_runs_faults() and relay_unknown_release_locked() both consult these. */
volatile bool pe_app_owner_foreign = false;

bool pe_app_owner_relay_unknown(void)
{
    return s_relay_unknown_fault_asserted;
}

/* LOW-2 (c)/(a): holders other than this module register explicitly (the boot safe-state
 * latches in main.c / main_control_bringup.c). The executor no longer infers a foreign holder
 * from the link bit: that inference raced a halt (false foreign, sticky until reboot) and
 * missed holders that asserted while the executor already held APP. Sticky for the boot by
 * design: it fails safe (APP stays held, relay ON refused). */
void profile_executor_note_external_app_hold(void)
{
    pe_app_owner_foreign = true;
}

bool pe_app_guard9_pending(void)
{
    return s_guard9_bookkeeping_pending;
}

void pe_app_release_recheck(SafetyLinkClass *safety)
{
    if (pe_app_owner_foreign && safety) {
        safety_link_set_fault_source(safety, SAFETY_FAULT_SRC_APP, true);
    }
}

static void relay_unknown_prelock_check(void)
{
    if (!s_exec.io) return;
    if (!kiln_io_relay_state_unknown(s_exec.io) && !s_relay_unknown_fault_asserted) return;
    if (kiln_io_relay_state_unknown(s_exec.io)) {
        ESP_LOGE(PE_TAG, "relay state unknown -- forcing relays off and holding the app fault source");
        (void)kiln_io_all_relays_off(s_exec.io);
    }
    if (kiln_io_relay_state_unknown(s_exec.io)) {
        /* LOW-2 (b): a level, not an edge. Publish the owner flag first, then assert APP on
         * EVERY pass while unknown: a locked halt that read the flag as false and deasserted
         * after our assert is repaired by the next pass. The assert is idempotent. */
        s_relay_unknown_fault_asserted = true;
        if (s_exec.safety) {
            safety_link_set_fault_source(s_exec.safety, SAFETY_FAULT_SRC_APP, true);
        }
    }
}

/* Must be called with s_exec.lock held. Releases only a hold this check took:
 * a guard-9 / global-fault assertion of the same bit stays. */
static void relay_unknown_release_locked(void)
{
    if (!s_relay_unknown_fault_asserted) return;
    if (s_exec.io && kiln_io_relay_state_unknown(s_exec.io)) return;
    s_relay_unknown_fault_asserted = false;
    if ((s_exec.global_fault_source & SAFETY_FAULT_SRC_APP) == 0 && !s_guard9_bookkeeping_pending &&
        !pe_app_owner_foreign && s_exec.safety) {
        safety_link_set_fault_source(s_exec.safety, SAFETY_FAULT_SRC_APP, false);
        pe_app_release_recheck(s_exec.safety); /* F5HOLDER LOW-2 */
    }
}

static bool guard9_take_lock_bounded(void)
{
    return xSemaphoreTake(s_exec.lock, pdMS_TO_TICKS(WATCHDOG_LOCK_TIMEOUT_MS)) == pdTRUE;
}

/* G12: how long K4 has been known closed (the "no current" notice needs it closed for NOCUR_K4_S); open or unknown restarts it */
void exec_k4_timer_tick(bool k4_closed, TickType_t kn)
{
    if (k4_closed && s_exec.k4_seen) s_exec.k4_closed_s += (float)ticks_to_ms(kn - s_exec.k4_prev_tick) / 1000.0f;
    else s_exec.k4_closed_s = 0.0f;
    s_exec.k4_seen = k4_closed;
    s_exec.k4_prev_tick = kn;
}

void watchdog_task_entry(void *arg)
{
    (void)arg;
    /* Edge-trigger for PROFILE_EXECUTOR_WD_ACTION_LOG_IDLE_TRIP -- declared
     * outside the for(;;) below so it persists across loop iterations (this
     * task never returns while running, so that's equivalent to `static`
     * here, just without implying re-entrancy this function never has), and
     * outside the switch case below because it's also read/cleared on ticks
     * that land on a different action entirely (see the reset just after the
     * switch). */
    bool s_idle_trip_logged = false;
    /* PC-link fault-source tracking (see profile_executor.h's
     * PROFILE_EXECUTOR_PC_LINK_ABORT_SILENCE_MS doc comment): unlike the
     * safety link, SAFETY_FAULT_SRC_PC_LINK is a level read back off
     * safety_link_get_fault_sources(), not something with its own "age since
     * last change" -- uart_bridge.c's link_watchdog_task re-asserts it every
     * UART_BRIDGE_LINK_CHECK_MS while down and clears it the moment the link
     * is back (see that task), so this task has to time the level itself:
     * the tick this bit was FIRST seen asserted, persisted across loop
     * iterations same as s_idle_trip_logged above. */
    bool pc_link_was_down = false;
    TickType_t pc_link_down_since_tick = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(WATCHDOG_CHECK_PERIOD_MS));

        /* LINK_PROTOCOL.md sec 8 / ROADMAP.md M6: "30 s silence aborts a
         * firing" -- distinct from, and much larger than, the 1.5 s
         * SAFETY_FAULT_SRC_SAFETY_LINK check safety_update_health() already
         * runs on every poll (that one only blocks *new* relay-on via
         * relay_authority_on_blocked(); a single dropped frame must not abort
         * a run already in progress). Queried outside s_exec.lock --
         * safety_link_get_status() takes its own lock and never blocks on the
         * far side, same "never talks to the peer" contract everything else
         * in this driver relies on. safety_link_is_stale() is the same pure
         * comparison safety_link.c uses for the 1.5 s case, just against the
         * larger threshold. */
        uint16_t safety_age_ms = SAFETY_LINK_AGE_NEVER;
        bool safety_diag_valid = false;
        bool safety_diag_tripped_any_age = false;
        uint8_t safety_diag_state = SAFETY_LINK_DIAG_STATE_INIT;
        uint8_t safety_diag_trip_reason = 0;
        uint16_t safety_diag_trip_mask = 0u;
        bool safety_k4_closed = false;
        uint32_t safety_reboot_seq = 0u;
        bool safety_diag_since_reboot = false;
        uint8_t safety_boot_reason = 0u;
        bool safety_status_ok = false;
        bool safety_boot_id_seen = false;
        bool safety_boot_id_valid = false; /* PF-04 */
        uint8_t safety_boot_id_value = 0u;
        uint32_t safety_diag_uptime_ms = 0u;
        if (s_exec.safety) {
            safety_link_status_t safety_status;
            if (safety_link_get_status(s_exec.safety, &safety_status) == ESP_OK) {
                safety_status_ok = true;
                safety_boot_id_seen = safety_status.pico_boot_id_ever_seen;
                safety_boot_id_valid = safety_status.pico_boot_id_valid;
                safety_boot_id_value = safety_status.pico_boot_id;
                safety_diag_uptime_ms = safety_status.diag_uptime_ms;
                safety_age_ms = safety_status.age_ms;
                /* F5HOLDERFX4 MED-1: the DIAG's own age is diag_frame_age_ms (age_ms is the STATUS
                 * frame's). safety_diag_valid = "fresh enough to act on as OK"; a cached TRIPPED is
                 * acted on at any age (safety_diag_tripped_any_age), never relabeled as OK. */
                safety_diag_valid = safety_status.diag_ever_received &&
                                     safety_status.diag_frame_age_ms <= SAFETY_LINK_DIAG_FRESH_MS;
                safety_diag_tripped_any_age = relay_authority_pico_tripped(&safety_status);
                safety_diag_state = safety_status.diag_state;
                safety_reboot_seq = safety_status.pico_reboot_seq;
                safety_diag_since_reboot = safety_status.diag_since_reboot;
                safety_boot_reason = safety_status.diag_boot_reason;
                safety_diag_trip_reason = safety_status.diag_trip_reason;
                safety_diag_trip_mask = safety_status.diag_trip_mask;
                /* SAFETYFX10 LOW-1: a trip inferred from a TRIP_EVENT newer than the DIAG has no DIAG reason;
                 * name the event's own reason instead of "none". */
                if (safety_diag_tripped_any_age && safety_status.diag_state != SAFETY_LINK_DIAG_STATE_TRIPPED) {
                    safety_diag_trip_reason = safety_status.trip_reason;
                }
                safety_k4_closed = safety_status.link_up && (safety_status.flags & SAFETY_FLAG_RELAY) != 0u;
            }
        }
        exec_k4_timer_tick(safety_k4_closed, xTaskGetTickCount());
        bool safety_link_silent_30s = s_exec.safety != NULL &&
                                       safety_link_is_stale(safety_age_ms, SAFETY_LINK_FIRING_ABORT_SILENCE_MS);
        /* The gap this closes (ROADMAP.md): the link staying HEALTHY while
         * the safety processor itself actively trips is a different failure
         * than the link going silent, and until now nothing here ever read
         * diag_state/diag_trip_reason at all -- relay_authority already
         * blocked new relay-on, but the run itself kept advancing its
         * schedule and both GUIs kept showing a firing in progress while the
         * kiln cooled. */
        /* F5HOLDERFX4 MED-1: a cached TRIPPED counts at any age (fail closed). */
        bool safety_processor_tripped = safety_diag_tripped_any_age;

        /* PC link loss (profile_executor.h's PROFILE_EXECUTOR_PC_LINK_ABORT_
         * SILENCE_MS): uart_bridge.c's link_watchdog_task asserts
         * SAFETY_FAULT_SRC_PC_LINK the whole time the PC/UART control link
         * is down and clears it the instant a frame or ACK is seen again --
         * read back here the same way safety_link_get_status() is read
         * above, outside s_exec.lock (safety_link_get_fault_sources() takes
         * its own lock and never blocks on the peer). This task has no
         * "age" for a level bit, so it times the level itself: latch the
         * tick on the rising edge, clear it the instant the bit drops. */
        bool pc_link_now_down = s_exec.safety != NULL &&
                                 (safety_link_get_fault_sources(s_exec.safety) & SAFETY_FAULT_SRC_PC_LINK) != 0;
        TickType_t pc_link_check_now = xTaskGetTickCount();
        if (pc_link_now_down && !pc_link_was_down) {
            pc_link_down_since_tick = pc_link_check_now;
        }
        pc_link_was_down = pc_link_now_down;
        bool pc_link_down_sustained = pc_link_now_down &&
            ticks_to_ms(pc_link_check_now - pc_link_down_since_tick) >= pc_link_abort_silence_ms();

        bool continue_after_lock_timeout = false;
        bool wdt_faulted = false;
        /* Guard 9 audit 2026-10-09 item 1: staleness is tested and the relays
         * are cut BEFORE s_exec.lock is touched. A control task that stalls
         * while holding the lock must not also blind its own watchdog. */
        uint32_t since_ms = 0;
        bool tick_stale = guard9_prelock_check(&since_ms);
        relay_unknown_prelock_check();
        if (!guard9_take_lock_bounded()) {
            /* Lock still held by someone else. Relays are already off and the
             * APP fault source is asserted (above); bookkeeping (state to
             * FAULTED, fault_reason) happens on a later pass once the lock is
             * obtainable. Nothing below may touch s_exec without the lock. */
            ESP_LOGE(PE_TAG, "guard 9: s_exec.lock not obtainable within %ums (tick_stale=%d, %lums)",
                     (unsigned)WATCHDOG_LOCK_TIMEOUT_MS, (int)tick_stale, (unsigned long)since_ms);
            continue_after_lock_timeout = true;
        }
        if (continue_after_lock_timeout) {
            /* No reconcile here: it must stay the single, LAST statement of the loop body
             * (test_heat_enable.c pins that), and it is only a retry -- next pass runs it. */
            continue;
        }

        /* LOW-2 (review 2): merge and assert guard 9 BEFORE relay_unknown_release_locked(), which
         * recomputes the link fault source from global_fault_source; otherwise APP drops briefly. */
        /* F1: carry a verdict latched on an earlier lock-timeout pass. */
        tick_stale = guard9_merge_pending(tick_stale, since_ms, &since_ms);
        if (tick_stale) {
            /* The relay cut itself already happened in guard9_prelock_check();
             * repeated here under the lock as a cheap idempotent retry (the
             * profile_executor_wd_decide() below classifies the STATE, this
             * part is unconditional). */
            if (tick_stale) {
                ESP_LOGE(PE_TAG, "control task tick stale for %lums -- forcing relays off (guard 9)",
                         (unsigned long)since_ms);
            }
            if (s_exec.io) {
                kiln_io_all_relays_off(s_exec.io);
            }
            io_segs_force_all_off(false);
            guard9_assert_stale_tick_fault();
        }
        relay_unknown_release_locked();

        /* profile_executor_wd_decide() (profile_executor.h) is the pure
         * classifier this pass extracted so it could be host-tested without
         * pulling in FreeRTOS/kiln_io/relay_authority -- see that header's
         * doc comment for the full reasoning. Every input it needs was
         * already gathered above (outside s_exec.lock for the safety_link_
         * get_status() call, per this task's own long-standing discipline);
         * this call only classifies, all the I/O (relay writes, logging,
         * state mutation) stays here in the caller. */
        profile_executor_wd_input_t wd_in;
        memset(&wd_in, 0, sizeof(wd_in));
        wd_in.tick_stale = tick_stale;
        wd_in.tick_stale_ms = since_ms;
        wd_in.safety_processor_tripped = safety_processor_tripped;
        wd_in.safety_trip_reason = safety_diag_trip_reason;
        wd_in.safety_link_silent_30s = safety_link_silent_30s;
        wd_in.pc_link_down_sustained = pc_link_down_sustained;
        wd_in.state_running_or_paused = (s_exec.state == PROFILE_EXEC_RUNNING ||
                                          s_exec.state == PROFILE_EXEC_PAUSED);
        wd_in.state_faulted = (s_exec.state == PROFILE_EXEC_FAULTED);
        profile_executor_wd_result_t wd_out = profile_executor_wd_decide(&wd_in);

        switch (wd_out.action) {
        case PROFILE_EXECUTOR_WD_ACTION_FAULT:
            /* "relays dropped and retried until the write succeeds" --
             * kiln_io_all_relays_off() is the same fail-toward-off call guard
             * 9 uses above; this task rechecks it every WATCHDOG_CHECK_
             * PERIOD_MS as long as the firing stays in this faulted state,
             * which is the retry LINK_PROTOCOL.md sec 8 asks for (the RETRY
             * case below is what performs those later rechecks). */
            ESP_LOGE(PE_TAG, "%s", wd_out.fault_reason);
            if (s_exec.io) {
                kiln_io_all_relays_off(s_exec.io);
            }
            io_segs_force_all_off(false); /* abnormal stop -- see escalate_guard_trip()'s branches */
            exec_enter_terminal_state(PROFILE_EXEC_FAULTED);
            strncpy(s_exec.fault_reason, wd_out.fault_reason, sizeof(s_exec.fault_reason) - 1);
            s_exec.fault_reason[sizeof(s_exec.fault_reason) - 1] = '\0';
            s_exec.fault_zone = -1;
            /* Same release as escalate_guard_trip()'s FAULTED branches --
             * this is guard 9, a second and independent path into FAULTED
             * (a dead control task, a silent safety link), and it must leave
             * relay ownership in the same clean state those do. */
            release_profile_relay_claim();
            wdt_faulted = true;
            break;
        case PROFILE_EXECUTOR_WD_ACTION_RETRY_RELAYS_OFF:
            /* Already faulted (this cause or another) but the underlying
             * condition (trip still latched, or link still silent) hasn't
             * cleared -- keep retrying the relay-off write per sec 8's
             * "dropped and retried until the write succeeds", without
             * touching fault_reason or re-triggering exec_run_state_note()
             * (wdt_faulted stays false: nothing NEW happened this tick). */
            if (s_exec.io) {
                kiln_io_all_relays_off(s_exec.io);
            }
            io_segs_force_all_off(false); /* keep retrying, same as the relay-off retry above */
            break;
        case PROFILE_EXECUTOR_WD_ACTION_LOG_IDLE_TRIP:
            /* Edge-triggered (s_idle_trip_logged just below) so a trip that
             * stays latched for minutes logs once, not once every
             * WATCHDOG_CHECK_PERIOD_MS. The GUIs surface this state
             * themselves by reading diag_state directly (main_page.html's
             * renderSafetyTrip(), ui_page_home.c's refresh()), so no shared
             * state needs adding here just for display. */
            if (!s_idle_trip_logged) {
                ESP_LOGW(PE_TAG, "safety processor tripped (%s) while idle -- no run to abort",
                         profile_executor_safety_trip_words(safety_diag_trip_reason));
            }
            s_idle_trip_logged = true;
            break;
        case PROFILE_EXECUTOR_WD_ACTION_NONE:
        default:
            break;
        }
        /* Reset the edge-trigger the moment the trip input itself clears,
         * outside the switch so it resets regardless of which action ran
         * this tick (a cleared trip that was previously IDLE-logged may
         * land on ACTION_NONE the very next tick, never revisiting the
         * LOG_IDLE_TRIP case body). */
        if (!safety_processor_tripped) {
            s_idle_trip_logged = false;
        }
        exec_weld_end_backstop(tick_stale || safety_processor_tripped || safety_link_silent_30s); /* WELD-REPORT: K4 of a finished firing never waits on a control task that stopped */
        run_snapshot_buf_t wdt_snap;
        if (wdt_faulted) {
            capture_run_snapshot(&wdt_snap);
        }
        xSemaphoreGive(s_exec.lock);

        /* Guard 9 is one of the few paths that can end a firing without the
         * control task ever running again, so it has to record the ending
         * itself -- otherwise a dead control task and a pulled plug look
         * identical next boot, which is precisely the confusion this record
         * exists to remove. Written from this task, outside the lock. */
        if (wdt_faulted) {
            exec_run_state_note(RUN_STATE_PHASE_FAULTED, &wdt_snap.snap);
        }

        /* Retry a heat-enable request that never landed (heat_enable.h). A
         * no-op unless a run is holding a claim whose REQUEST_ENABLE was
         * refused -- which is exactly the "started while the safety link was
         * down, link came back mid-run" case that would otherwise leave a
         * firing running to completion with K4 open. This task, not the
         * control task: it is the one that already runs at a slow fixed
         * period and does not hold s_exec.lock here, and a blocking link
         * exchange must not sit inside the control tick.
         *
         * LAST in the loop body, deliberately, and this ordering is
         * load-bearing (2026-09-15 review of 8813bedd, finding HIGH-2).
         * It used to be FIRST, immediately after the vTaskDelay(). That call
         * can block for ~5.2 s in the worst case -- send_enable("retry") ->
         * he_flush_release_blocking() -> the safety link's xact_lock timeout
         * (see heat_enable.c's HE_FLUSH_MAX_ATTEMPTS comment for the
         * derivation) -- and every guard-9 check in this body sits BEHIND it:
         * the WATCHDOG_TICK_DEAD_MS (10 s) stale-tick test, the 30 s
         * safety-link silence abort, and the safety-processor trip check. A
         * worst-case block at the top of the body therefore pushed guard 9's
         * effective detection latency from roughly 10-12 s toward roughly
         * 15 s -- on the one task whose entire purpose is to still work when
         * the control task does not.
         *
         * Moving it here costs nothing: nothing in this loop body reads or
         * writes heat-enable state, so no computation above depends on the
         * reconcile having already run this tick, and the retry itself is
         * level-triggered (it re-examines s_he.pending/held_mask/granted from
         * scratch every call), not edge-triggered -- so running it one tick
         * "late" relative to the old position is indistinguishable from
         * running it at the old position one tick later. Everything above is
         * either loop-local (pc_link_*, s_idle_trip_logged) or read fresh
         * from safety_link/s_exec under their own locks. Keep it last: a new
         * blocking call must not be put ahead of the staleness checks either.
         */
        /* F1: tell heat_enable what the Pico reports so a lost grant is re-requested. */
        uint32_t wdt_now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
        /* PF-04: Pico boot id + "Pico booted before this ESP" (DIAG uptime beyond the ESP's own); invalid defaults
         * when the status read failed. */
        heat_enable_note_pico_boot_identity(safety_status_ok && safety_boot_id_valid, safety_boot_id_value,
                                            safety_status_ok && safety_diag_since_reboot &&
                                                safety_diag_uptime_ms > wdt_now_ms);
        /* A failed status read must never feed reboot seq 0 (looks like a reboot). */
        if (safety_status_ok) {
            heat_enable_note_boot_id_seen(safety_boot_id_seen); /* PF-01: before the reboot rule */
            heat_enable_note_pico_boot(safety_reboot_seq, safety_diag_since_reboot, safety_boot_reason, wdt_now_ms);
        }
        /* A DIAG from before the latest Pico reboot describes the old boot: feed
         * INIT so its ARMED cannot satisfy the new boot's K4 check (LOW-3). */
        heat_enable_note_pico_trip_info(safety_diag_since_reboot ? safety_diag_trip_reason : 0u,
                                        safety_diag_since_reboot ? safety_diag_trip_mask : 0u);
        heat_enable_note_pico_state(safety_diag_valid,
                                    safety_diag_since_reboot ? safety_diag_state : SAFETY_LINK_DIAG_STATE_INIT,
                                    safety_k4_closed, wdt_now_ms);
        /* Safety-link fix batch 2 (MED-1, MED-2): an executor-initiated pause
         * (non-blocking: relays off, claim released, release frame deferred to
         * safety_poll_task) instead of a firing that runs cold with K4 open.
         * Before reconcile so a withdrawn request is not retried. */
        bool hold_reboot = heat_enable_reboot_hold();
        bool hold_unconfirmed = !hold_reboot && heat_enable_grant_unconfirmed();
        if (hold_reboot) {
            /* PF-03: a latch from the claimless lost-trip rule is not a fatal reboot. */
            if (heat_enable_reboot_hold_first_sight()) {
                /* PF-04: the Pico was already running a fatal boot reason when this controller started. */
                (void)profile_executor_pause_with_reason_bounded("pico_fatal_before_esp_boot");
                (void)autotune_engine_abort_bounded("pico_fatal_before_esp_boot", 100u);
            } else if (heat_enable_reboot_hold_lost_trip_only()) {
                (void)profile_executor_pause_with_reason_bounded("pico_lost_trip_latched");
                (void)autotune_engine_abort_bounded("pico_lost_trip_latched", 100u);
            } else if (heat_enable_reboot_hold_repeated_benign()) {
                (void)profile_executor_pause_with_reason_bounded("pico_repeated_reboot");
                (void)autotune_engine_abort_bounded("pico_repeated_reboot", 100u);
            } else {
                (void)profile_executor_pause_with_reason_bounded("pico_fatal_reboot");
                /* Autotune has no pause state: abort is its equivalent (relays off). */
                (void)autotune_engine_abort_bounded("pico_fatal_reboot", 100u);
            }
        } else if (heat_enable_boot_id_unseen_blocked()) {
            /* PR-04: no Pico boot id yet -> heat withheld; say so instead of running cold silently. */
            (void)profile_executor_pause_with_reason_bounded("pico_boot_id_unseen");
            /* HH-03: autotune has no pause state; abort so it does not run cold without a reason. */
            (void)autotune_engine_abort_bounded("pico_boot_id_unseen", 100u);
        } else if (hold_unconfirmed) {
            (void)profile_executor_pause_with_reason_bounded("heat_grant_unconfirmed");
            (void)autotune_engine_abort_bounded("heat_grant_unconfirmed", 100u);
        }
        heat_enable_reconcile();
    }
}

