/* Stand-ins that answer from the scenario: kiln status, executor, cooling, zones, relays, autotune. No control, guard or
 * autotune code runs; temperatures follow the example curves of the scenario file. Listed in README.md. */
#include <math.h>
#include <time.h>
#include <stdio.h>
#include <string.h>
#include "scenario.h"
#include "dashboard_http.h"
#include "profile_executor.h"
#include "profile_executor_weak_release.h"
#include "autotune_engine.h"
#include "cooling_service.h"
#include "zones_config_accessors.h"
#include "zones_config_query.h"
#include "thermo_owner.h"
#include "unit_pref.h"
#include "lvgl_port.h"
#include "fake_time.h"

/* ---- helpers ---- */
static uint8_t trip_reason_code(void)
{
    static const struct { const char *s; uint8_t r; } map[] = {{"S1", 1}, {"S2", 2}, {"S3", 3}, {"S5", 5}, {"S6a", 6}, {"S6b", 7}, {"S7", 8},
                                                                 {"S8", 9}, {"S9", 10}, {"S11", 12}, {"S12", 13}, {"S13", 14}};
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) if (!strcmp(map[i].s, g_sc.trip_reason)) return map[i].r;
    return 1;
}
static bool zone_active(int z) { return z < g_sc.zones; }
static double avg_c(void)
{
    double s = 0; int n = 0;
    for (int z = 0; z < g_sc.zones; z++) { bool v; double c = scenario_temp_c(z, &v); if (v) { s += c; n++; } }
    return n ? s / n : 20.0;
}
static double max_c(void)
{
    double m = -1e9; int n = 0;
    for (int z = 0; z < g_sc.zones; z++) { bool v; double c = scenario_temp_c(z, &v); if (v && c > m) { m = c; n++; } }
    return n ? m : 20.0;
}
static bool run_heats(void) { return g_sc.state == SC_HEATING || g_sc.state == SC_HOLDING || g_sc.state == SC_HELD_BACK || g_sc.state == SC_AUTOTUNE; }
static double zone_duty(int z)
{
    if (!run_heats() && g_sc.state != SC_PAUSED) return 0.0;
    if (g_sc.state == SC_PAUSED) return 0.0;
    /* same curve as the web part (preview_state.py duty): base 1.0 stays 1.0, else base plus a slow wobble */
    double base = g_sc.temps[z].duty;
    if (base >= 0.99) return 1.0;
    double d = base + 0.10 * sin(g_sc.t / 53.0 + z * 2.0);
    return d < 0.05 ? 0.05 : (d > 0.98 ? 0.98 : d);
}

/* ---- units: the scenario's C/F choice ---- */
unit_pref_t unit_pref_get(void) { return g_sc.unit_f ? UNIT_PREF_FAHRENHEIT : UNIT_PREF_CELSIUS; }
esp_err_t unit_pref_set_ex(unit_pref_t pref, bool *out_adopted) { g_sc.unit_f = (pref == UNIT_PREF_FAHRENHEIT); if (out_adopted) *out_adopted = true; return ESP_OK; }
const char *unit_pref_suffix(unit_pref_t pref) { return pref == UNIT_PREF_FAHRENHEIT ? "F" : "C"; }
float unit_pref_convert(float value_c, unit_pref_t pref, unit_pref_kind_t kind)
{
    if (pref != UNIT_PREF_FAHRENHEIT) return value_c;
    return kind == UNIT_PREF_KIND_ABSOLUTE ? value_c * 1.8f + 32.0f : value_c * 1.8f;
}

/* ---- zones (one thermocouple and one heater relay per zone) ---- */
uint8_t zones_config_get_thermo_count(void) { return (uint8_t)g_sc.zones; }
bool zones_config_get_name(uint8_t z, char *out, size_t cap) { if (z >= g_sc.zones) return false; snprintf(out, cap, "%s", g_sc.setup_complete ? g_sc.zone_names[z] : ""); return true; }
bool zones_config_get_relay_mask(uint8_t z, uint8_t *m) { if (z >= g_sc.zones) return false; *m = (uint8_t)(1u << z); return true; }
bool zones_config_get_thermo_mask(uint8_t z, uint8_t *m) { if (z >= g_sc.zones) return false; *m = (uint8_t)(1u << z); return true; }
bool zones_config_get_relay_name(uint8_t n, char *out, size_t cap) { (void)n; if (cap) out[0] = 0; return true; }
bool zones_config_get_zone_type(uint8_t z, zone_type_t *t) { if (z >= g_sc.zones) return false; *t = ZONE_TYPE_HEATER; return true; }
bool zones_config_get_control_mode(uint8_t z, zone_control_mode_t *m) { if (z >= g_sc.zones) return false; *m = ZONE_CONTROL_MODE_PID; return true; }
bool zones_config_get_cal_offset(uint8_t z, float *c) { if (z >= g_sc.zones) return false; *c = 0.0f; return true; } /* OFFSETWARN: the example kiln has no offset */
bool zones_config_get_load_fault(zones_cfg_load_fault_t *out) { memset(out, 0, sizeof(*out)); return false; } /* false = nothing latched */
bool zones_config_get_migration_persist_fault(zones_cfg_migration_persist_fault_t *out) { memset(out, 0, sizeof(*out)); return false; }
bool zones_config_get_max_ramp(uint8_t z, float *r) { (void)z; *r = 600.0f; return true; }
bool zones_config_get_temp_limits(uint8_t z, float *hi, float *lo) { if (z >= g_sc.zones) return false; *hi = 1260.0f; *lo = 0.0f; return true; } /* AGEFW-3: the stated maximum of the example kiln (the web mock says 1260 C too) */
bool zones_config_get_model(uint8_t z, float *k, float *tau, float *dead) { (void)z; *k = 1500.0f; *tau = 1800.0f; *dead = 120.0f; return true; }
bool zone_model_at(uint8_t z, float T_c, float *k, float *tau, float *dead) { (void)T_c; return zones_config_get_model(z, k, tau, dead); }
bool zones_config_get_model_source(uint8_t z, uint8_t *s) { (void)z; *s = 0; return true; }
bool zones_config_get_model_fit_context(uint8_t z, float *fit, float *amb) { (void)z; *fit = 800.0f; *amb = 22.0f; return true; }
bool zones_config_get_loss_model(uint8_t z, uint8_t *src, float *a, float *b, float *amb, float *lo, float *hi)
{ (void)z; *src = 0; *a = 0; *b = 0; *amb = 22.0f; *lo = 0; *hi = 0; return true; }
bool zones_config_get_tuning_quality(uint8_t z, zone_tuning_quality_t *q) { (void)z; memset(q, 0, sizeof(*q)); return true; }
bool coupling_at(uint8_t z, float T_c, float out_row[MAX31856_CHANNEL_COUNT]) { (void)z; (void)T_c; for (int i = 0; i < MAX31856_CHANNEL_COUNT; i++) out_row[i] = 0; return false; }

/* ---- thermocouple readings ---- */
esp_err_t thermo_owner_command_read_all(MAX31856Reading *out, size_t max_readings, size_t *out_count)
{
    size_t n = 0;
    for (int z = 0; z < g_sc.zones && n < max_readings; z++) {
        bool v; double c = scenario_temp_c(z, &v);
        memset(&out[n], 0, sizeof(out[n]));
        out[n].channel = (uint8_t)z; out[n].tc_temperature_c = (float)c; out[n].cj_temperature_c = 33.0f;
        out[n].fault_status = v ? 0 : 1; out[n].continuous = true;
        n++;
    }
    *out_count = n;
    return ESP_OK;
}

/* ---- kiln status as the home, temperature, safety and diagnostics pages read it ---- */
void dashboard_get_status(dashboard_status_t *s)
{
    memset(s, 0, sizeof(*s));
    s->io_ready = true;
    for (int z = 0; z < g_sc.zones && z < KILN_IO_RELAY_COUNT - 1; z++) s->relay_on[z] = zone_duty(z) > 0.5;
    s->relay_on[KILN_IO_RELAY_COUNT - 1] = run_heats();
    for (int i = 0; i < KILN_IO_RELAY_COUNT; i++) s->relay_cycles[i] = 18250u + (uint32_t)i * 1200u;
    s->thermo_ready = true;
    s->channel_count = (size_t)g_sc.zones;
    for (int z = 0; z < g_sc.zones; z++) {
        bool v; double c = scenario_temp_c(z, &v);
        s->channels[z].channel = (uint8_t)z; s->channels[z].temp_c = (float)c; s->channels[z].cj_c = 33.0f;
        s->channels[z].valid = v; s->channels[z].fault_status = v ? 0 : 1; s->channels[z].stale = false;
    }
    s->safety_ready = !g_sc.safety_down;
    s->zones_config_valid = g_sc.setup_complete;
    s->safety_temp_valid = true; s->safety_temp_c = (float)avg_c() + 2.0f; s->safety_tc_is_separate_sensor = true;
    s->enclosure_temp_valid = true; s->enclosure_temp_c = 38.0f;
    double w = 0, amps = 0;
    for (int z = 0; z < g_sc.zones; z++) { double a = g_sc.temps[z].current_a * (zone_duty(z) > 0.0 ? 1.0 : 0.0); s->ct_current_a[z] = (float)a; amps += a; w += a * 240.0; }
    s->ct_counts_valid = true;
    s->power_valid = !g_sc.safety_down; s->power_w = (float)w;
    s->safety_relay_known = true; s->safety_relay_energized = run_heats() && !g_sc.has_trip;
    s->safety_heating_enabled = !g_sc.has_trip;
    s->safety_tripped = g_sc.has_trip;
    s->self_protocol_version = 17; s->link_version_known = true; s->link_version_compatible = true; s->peer_protocol_version = 17; s->peer_min_compatible = 15;
    s->drdy_provider = true;
    s->diag_ever_received = true;
    s->diag_state = g_sc.has_trip ? SAFETY_LINK_DIAG_STATE_TRIPPED : SAFETY_LINK_DIAG_STATE_ARMED;
    s->diag_age_ms = g_sc.safety_down ? 0xFFFFu : 200u; s->diag_frame_age_ms = g_sc.safety_down ? 60000u : 200u;
    s->diag_trip_reason = g_sc.has_trip ? trip_reason_code() : 0;
    s->diag_trip_mask = g_sc.has_trip ? (uint16_t)(1u << (trip_reason_code() - 1)) : 0;
    if (g_sc.has_trip) {
        s->trip_event_ever_received = true; s->trip_reason = trip_reason_code(); s->trip_event_age_ms = 90000u;
        s->trip_safety_tc_c = (float)avg_c(); s->trip_deciding_threshold = 1300.0f; s->diag_trip_seq_known = true; s->diag_trip_seq = 1; s->trip_last_seq = 1;
    }
    s->safety_build_known = true; snprintf(s->safety_build_commit, sizeof(s->safety_build_commit), "0123abc"); snprintf(s->safety_build_datetime, sizeof(s->safety_build_datetime), "Jan  1 2027 12:00:00");
    s->safety_config_version = 3; s->safety_config_crc = 0xBEEF;
    s->fw_version_known = true; snprintf(s->fw_version, sizeof(s->fw_version), "1.0.0-preview"); snprintf(s->fw_build, sizeof(s->fw_build), "Jan  1 2027 12:00:00");
    s->uptime_s = (uint32_t)(fake_time_now_us() / 1000000u);
    s->reset_reason = "Power on";
    s->heap_internal_free = 148480; s->heap_internal_largest_free_block = 98304; s->heap_internal_min_free = 121344; s->heap_internal_total = 335872;
    s->heap_spiram_free = 7340032; s->heap_spiram_largest_free_block = 7208960; s->heap_spiram_min_free = 7200000; s->heap_spiram_total = 8388608;
    s->heap_dma_free = 90000; s->heap_dma_largest_free_block = 80000; s->heap_dma_min_free = 70000; s->heap_dma_total = 120000;
    s->flash_size_known = true; s->flash_size = 16u * 1024 * 1024; s->flash_partition_size = 2u * 1024 * 1024; s->flash_used_known = true; s->flash_used = 1400000;
    s->temp_unit = unit_pref_get();
    s->time_synced = true; s->time_now_epoch = time(NULL); /* real clock, like the web part, so "done about ..." agrees */
    { long tzs = 0, bias = 0; int dl = 0; _get_timezone(&tzs); _get_daylight(&dl); _get_dstbias(&bias);
      struct tm lt; time_t nw = time(NULL); localtime_s(&lt, &nw); if (lt.tm_isdst > 0) tzs += bias;
      snprintf(s->time_tz, sizeof(s->time_tz), "LOC%ld:%02ld", tzs / 3600, (tzs < 0 ? -tzs : tzs) % 3600 / 60); }
    s->aux_enabled_mask = 0;
}
bool dashboard_http_estop_asserted(void) { return false; }
esp_err_t dashboard_safety_clear_trip(void) { g_sc.has_trip = false; if (g_sc.state == SC_FAULT) scenario_set_state(SC_IDLE); return ESP_OK; }
dashboard_relay_result_t dashboard_set_relay(uint8_t relay_index, bool on, uint32_t *src)
{
    (void)on; if (src) *src = 0;
    if (relay_index < 1 || relay_index > KILN_IO_RELAY_COUNT) return DASHBOARD_RELAY_ERR_RANGE;
    return run_heats() ? DASHBOARD_RELAY_ERR_RUNNING : DASHBOARD_RELAY_OK; /* the preview does not switch anything */
}
void dashboard_plan_exec_fields_bar(const profile_exec_status_t *st, int64_t *total, uint32_t *elapsed, int64_t *remaining, bool *is_estimate)
{
    (void)st;
    *elapsed = (uint32_t)scenario_elapsed_s();
    *remaining = (int64_t)scenario_remaining_s();
    *total = (int64_t)*elapsed + *remaining;
    *is_estimate = false;
}

/* ---- executor status and the firing commands: only the scenario state changes ---- */
void profile_executor_get_status(profile_exec_status_t *o)
{
    memset(o, 0, sizeof(*o));
    switch (g_sc.state) {
    case SC_IDLE: o->state = PROFILE_EXEC_IDLE; break;
    case SC_PAUSED: o->state = PROFILE_EXEC_PAUSED; break;
    case SC_COOLING: case SC_FINISHED: case SC_FINISHED_SHORT: o->state = PROFILE_EXEC_DONE; break;
    case SC_FAULT: o->state = PROFILE_EXEC_FAULTED; break;
    default: o->state = PROFILE_EXEC_RUNNING; break;
    }
    bool has_run = g_sc.state != SC_IDLE;
    if (has_run) {
        o->profile_id = (g_sc.state == SC_AUTOTUNE) ? PROFILE_EXEC_AT_PROFILE_ID : 1;
        snprintf(o->profile_name, sizeof(o->profile_name), "%s", g_sc.state == SC_AUTOTUNE ? "Autotune" : g_sc.profile);
        o->zone_mask = (uint8_t)((1u << g_sc.zones) - 1u);
        o->segment_count = (uint8_t)g_sc.segments; o->segment_index = (uint8_t)(g_sc.segment > 0 ? g_sc.segment - 1 : 0);
        o->dwelling = g_sc.state == SC_HOLDING || g_sc.seg_is_hold;
        o->target_c = (float)g_sc.setpoint_c;
        o->total_elapsed_s = (uint32_t)scenario_elapsed_s();
        o->segment_elapsed_s = o->total_elapsed_s % 3600u;
        o->dwell_remaining_s = o->dwelling ? (uint32_t)(scenario_remaining_s() > 3600 ? 3600 : scenario_remaining_s()) : 0;
        o->finish_short = g_sc.state == SC_FINISHED_SHORT;
        o->run_start_c = (float)g_sc.temps[0].start_c;
        o->ramp_lock_held = g_sc.state == SC_HELD_BACK;
        if (g_sc.held_back_zone >= 0) o->ramp_lock_lagging_mask = (uint8_t)(1u << g_sc.held_back_zone);
        /* a short example plan: ramp to 600, ramp to the setpoint of this segment, hold, ramp to the peak, a vent step (relay, blocking, 10 min: segment 5, shown by a scenario with 6 segments), hold */
        static const float tg[6] = {600, 900, 900, 1222, 0, 1222}; static const float rr[6] = {200, 150, 0, 100, 0, 0}; static const uint8_t dw[6] = {0, 0, 20, 0, 10, 10};
        for (int i = 0; i < 6 && i < PROFILE_MAX_SEGMENTS; i++) {
            o->segments[i].target_c = tg[i]; o->segments[i].ramp_c_per_hr = rr[i]; o->segments[i].dwell_min = dw[i];
            if (i == 4) { o->segments[i].seg_kind = PROFILE_SEG_KIND_RELAY_IO; o->segments[i].io_target = PROFILE_IO_TARGET_RELAY_BASE; o->segments[i].io_state = 1; o->segments[i].io_blocking = 1; }
        }
        snprintf(o->pause_reason, sizeof(o->pause_reason), "%s", g_sc.state == SC_PAUSED ? "operator request" : "");
    }
    if (g_sc.state == SC_FAULT) {
        o->fault_guard = 1;
        snprintf(o->fault_reason, sizeof(o->fault_reason), "%s", g_sc.has_trip ? g_sc.trip_text : "Stopped by a fault");
    }
    for (int z = 0; z < 3; z++) {
        bool v = false; double c = scenario_temp_c(z, &v);
        profile_exec_zone_status_t *zs = &o->zones[z];
        zs->active = has_run && z < g_sc.zones;
        zs->actual_c = (float)c; zs->actual_valid = v && z < g_sc.zones;
        zs->duty = (float)zone_duty(z); zs->relay_commanded_on = zs->duty > 0.5f;
        zs->control_mode = ZONE_CONTROL_MODE_PID;
        zs->faulted = g_sc.state == SC_FAULT && z == g_sc.trip_zone;
        if (g_sc.held_back_zone == (int)z && zs->active) { zs->ramp_lag_sustained = true; zs->ramp_lag_held_s = 240.0f; zs->ramp_lag_commanded_rate_c_per_hr = 150.0f; zs->ramp_lag_achieved_rate_c_per_hr = 110.0f; } /* what the executor reports once a zone has held the others back for 30 s */
        if (zone_active(z) && g_sc.tc_lost[z]) o->tc_fall_mask |= (uint8_t)(1u << z);
    }
    o->tc_held_mask = 0;
    o->weld_mask = (uint8_t)g_sc.weld_mask; /* WELD-REPORT */
}
bool profile_executor_get_active_id(uint8_t *out_id) { profile_exec_status_t s; profile_executor_get_status(&s); *out_id = s.profile_id; return s.state == PROFILE_EXEC_RUNNING || s.state == PROFILE_EXEC_PAUSED; }
void profile_executor_get_weak_release(profile_exec_weak_release_t *o) { memset(o, 0, sizeof(*o)); o->zone = -1; o->defer_slow = g_sc.deferred; if (!g_sc.after_reboot && g_sc.state == SC_FINISHED_SHORT && g_sc.release_reason > 0) { o->reason = (uint8_t)g_sc.release_reason; o->mask = (uint8_t)g_sc.release_mask; o->zone = 0; } }
uint8_t profile_executor_run_limit_h(void) { return 36; } /* TIMELIMIT: the default */
int64_t profile_executor_start_plan_s(const profile_t *p) { (void)p; return 0; } /* LEFTOVERS-1: the preview has no live kiln */
bool profile_executor_state_is_faulted(void) { return g_sc.state == SC_FAULT; }
bool profile_executor_run(uint8_t id, char *err, size_t cap)
{
    (void)err; (void)cap;
    if (id < 100) snprintf(g_sc.profile, sizeof(g_sc.profile), "Profile %u", id); else snprintf(g_sc.profile, sizeof(g_sc.profile), "Built-in %u", id);
    g_sc.segment = 1; g_sc.segments = 5; g_sc.seg_is_hold = false; g_sc.setpoint_c = 600; g_sc.final_c = 1222;
    g_sc.elapsed0_s = 0; g_sc.remaining0_s = 8 * 3600; g_sc.t_state = g_sc.t;
    for (int z = 0; z < 3; z++) { g_sc.temps[z].start_c = scenario_temp_c(z, NULL); g_sc.temps[z].rate_c_per_min = 3.4; g_sc.temps[z].min_c = 20; g_sc.temps[z].max_c = 1260; if (g_sc.temps[z].duty < 0.5) g_sc.temps[z].duty = 0.8; if (g_sc.temps[z].current_a < 1) g_sc.temps[z].current_a = 36; }
    g_sc.t = 0; g_sc.t_state = 0;   /* the example curve restarts from the temperature at the press */
    scenario_set_state(SC_HEATING);
    return true;
}
void profile_executor_halt(void) { scenario_set_state(SC_IDLE); }
bool profile_executor_pause(void) { if (!run_heats()) return false; scenario_set_state(SC_PAUSED); return true; }
bool profile_executor_resume(void) { if (g_sc.state != SC_PAUSED || g_sc.has_trip) return false; scenario_set_state(SC_HEATING); return true; }
/* the real reason text of a resume refused for a latched safety trip (relay_authority_start_blocked) */
bool profile_executor_resume_refusal(char *out, size_t cap)
{
    if (!g_sc.has_trip || g_sc.state != SC_PAUSED) { if (cap) out[0] = '\0'; return false; }
    snprintf(out, cap, "the safety processor tripped (%s). Release the E-stop, then press Clear Trip -- resume", g_sc.trip_reason);
    return true;
}

/* kiln temperature log: the curve itself, sampled backwards from "now" */
bool profile_executor_kiln_log_view(profile_kiln_log_view_t *v)
{
    memset(v, 0, sizeof(*v));
    v->valid = true; v->interval_s = 30;
    bool firing = g_sc.state != SC_IDLE;
    v->firing = firing;
    v->closed = g_sc.state == SC_FINISHED || g_sc.state == SC_FINISHED_SHORT;
    double span = firing ? scenario_elapsed_s() : g_sc.t + 600.0;
    if (g_sc.state == SC_COOLING) span += 600.0;
    v->end_off_s = (uint32_t)(span < 60.0 ? 60.0 : span);
    return true;
}
static double log_time_at(float off_s)
{
    double span = 0; profile_kiln_log_view_t v; profile_executor_kiln_log_view(&v); span = v.end_off_s;
    return g_sc.t - (span - off_s);
}
size_t profile_executor_kiln_log_sample(const float *off_s, size_t n, float *out_temp_c, float *out_set_c)
{
    size_t valid = 0;
    profile_kiln_log_view_t v; profile_executor_kiln_log_view(&v);
    double t_save = g_sc.t;
    for (size_t i = 0; i < n; i++) {
        if (off_s[i] > (float)v.end_off_s) { out_temp_c[i] = NAN; out_set_c[i] = NAN; continue; }
        double lt = log_time_at(off_s[i]);
        double pre_len = v.end_off_s - t_save;            /* history length before the scenario was loaded */
        double s = 0; int c = 0;
        if (lt < 0.0 && v.firing && pre_len > 1.0) {
            /* before the scenario clock started there is no curve to follow: draw a ramp like the web part's plan
               (up from room temperature to the value at load; cooling states climb to the peak first) */
            g_sc.t = 0; double t0 = 0; int c0 = 0;
            for (int z = 0; z < g_sc.zones; z++) { bool ok; double x = scenario_temp_c(z, &ok); if (ok) { t0 += x; c0++; } }
            t0 = c0 ? t0 / c0 : 24.0;
            double f = off_s[i] / pre_len, cold = 24.0, tv;
            bool cool = g_sc.state == SC_COOLING || g_sc.state == SC_FINISHED || g_sc.state == SC_FINISHED_SHORT;
            double pk = g_sc.final_c > t0 ? (double)g_sc.final_c : t0;
            if (!cool) tv = cold + (t0 - cold) * f;
            else if (f < 0.55) tv = cold + (pk - cold) * (f / 0.55);
            else if (f < 0.60) tv = pk;
            else tv = pk + (t0 - pk) * ((f - 0.60) / 0.40);
            s = tv; c = 1;
        } else {
            g_sc.t = lt;
            for (int z = 0; z < g_sc.zones; z++) { bool ok; double x = scenario_temp_c(z, &ok); if (ok) { s += x; c++; } }
        }
        out_temp_c[i] = c ? (float)(s / c) : NAN;
        if (c && v.firing && g_sc.final_c > 0 && out_temp_c[i] > (float)g_sc.final_c) out_temp_c[i] = (float)g_sc.final_c;   /* the history never rises above the plan peak */
        out_set_c[i] = (v.firing && c) ? (float)fmin(g_sc.final_c, s / c + 12.0) : NAN;
        if (c) valid++;
    }
    g_sc.t = t_save;
    return valid;
}
float profile_executor_kiln_log_live_c(void) { return (float)avg_c(); }

/* ---- cooling ---- */
void cooling_service_get(cooling_report_t *r)
{
    memset(r, 0, sizeof(*r));
    if (g_sc.state == SC_COOLING || g_sc.state == SC_FINISHED || g_sc.state == SC_FINISHED_SHORT) {
        r->info.state = COOLING_COOLING;
        r->info.rate_valid = g_sc.has_cooling; r->info.rate_c_per_h = (float)(-g_sc.cool_rate * 60.0 * -1.0);
        r->info.rate_c_per_h = (float)fabs(g_sc.cool_rate * 60.0);
        r->info.hot_c = (float)max_c(); r->info.safe_c = (float)(g_sc.has_cooling ? g_sc.safe_open_c : 100.0);
        double hot = max_c();
        if (hot <= r->info.safe_c) r->info.state = COOLING_SAFE;
        else if (r->info.rate_c_per_h > 1.0f) { r->info.eta_valid = true; r->info.eta_s = (uint32_t)((hot - r->info.safe_c) / r->info.rate_c_per_h * 3600.0); }
    }
}

/* ---- autotune: reports only what the scenario says ---- */
bool autotune_engine_is_active(void) { return g_sc.state == SC_AUTOTUNE; }
bool autotune_engine_is_active_unlocked(void) { return g_sc.state == SC_AUTOTUNE; }
bool autotune_engine_allzones_active(void) { return g_sc.state == SC_AUTOTUNE; }
bool autotune_engine_allzones_active_unlocked(void) { return g_sc.state == SC_AUTOTUNE; }
bool autotune_engine_allzones_ended_reason_unlocked(char *out, size_t cap) { if (out && cap) out[0] = '\0'; return false; } /* ATWIN L2: the preview never shows an ended autotune */
bool autotune_engine_get_warmup_hold(void) { return g_sc.state == SC_AUTOTUNE && !strcmp(g_sc.at_phase, "holding"); }
void autotune_engine_abort_operator(const char *reason) { (void)reason; scenario_set_state(SC_IDLE); }
