#include "autotune_engine_internal.h"
#include "profile_feasibility.h"
#include "safety_cfg_store.h"
#include "thermo_channel_read.h"
#include "thermo_combine.h"
#include "unit_pref.h"

/* All-zones (M1) autotune, E3f skeleton (docs/AUTOTUNE_ALL_ZONES_PLAN.md, "E3 split"): the tuned set, the start estimate
 * and the refusals decided before any heat. There is no heat path yet; a start that passes every refusal returns "not
 * available". Everything here runs on the caller's stack and takes no lock except a brief s_at.lock peek; every helper is
 * its own noinline frame so the entry's own locals stay small. See autotune_engine_internal.h for the five-way split. */

#if defined(_MSC_VER)
#define AZ_NOINLINE /* cl.exe host tests: no GCC attribute syntax */
#else
#define AZ_NOINLINE __attribute__((noinline))
#endif

/* ---- tuned set ----------------------------------------------------------------------------------------------- */

static AZ_NOINLINE uint8_t az_zone_reason(uint8_t z)
{
    if (zone_is_on_off(z)) return AUTOTUNE_AZ_EXCL_ON_OFF;
    if (zone_is_monitor_only(z)) return AUTOTUNE_AZ_EXCL_MONITOR_ONLY;
    zone_control_mode_t mode = ZONE_CONTROL_MODE_OFF;
    if (!zones_config_get_control_mode(z, &mode) || mode == ZONE_CONTROL_MODE_OFF) return AUTOTUNE_AZ_EXCL_MODE_OFF;
    if (mode == ZONE_CONTROL_MODE_BANGBANG) return AUTOTUNE_AZ_EXCL_BANGBANG;
    uint8_t rmask = 0;
    if (!zones_config_get_relay_mask(z, &rmask) || rmask == 0u) return AUTOTUNE_AZ_EXCL_NO_RELAY;
    uint8_t tmask = 0;
    /* J7 (the Pico safety thermocouple) is one thermocouple like any channel. */
    if (!zones_config_get_thermo_mask(z, &tmask) || tmask == 0u || (tmask & (tmask - 1u)) != 0u) {
        return AUTOTUNE_AZ_EXCL_TC_COUNT;
    }
    return AUTOTUNE_AZ_EXCL_NONE;
}

void autotune_az_tuned_set(autotune_az_set_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    uint8_t n = zones_config_get_thermo_count();
    if (n > MAX31856_CHANNEL_COUNT) n = MAX31856_CHANNEL_COUNT;
    out->zone_count = n;
    for (uint8_t z = 0; z < n; z++) {
        out->reason[z] = az_zone_reason(z);
        if (out->reason[z] == AUTOTUNE_AZ_EXCL_NONE) out->tuned_mask |= (uint8_t)(1u << z);
    }
}

const char *autotune_az_excl_str(uint8_t reason)
{
    switch ((autotune_az_excl_t)reason) {
    case AUTOTUNE_AZ_EXCL_NONE: return "tuned";
    case AUTOTUNE_AZ_EXCL_ON_OFF: return "on/off device, not a heater";
    case AUTOTUNE_AZ_EXCL_MONITOR_ONLY: return "monitor only (relay used as an aux output)";
    case AUTOTUNE_AZ_EXCL_MODE_OFF: return "control mode is off";
    case AUTOTUNE_AZ_EXCL_BANGBANG: return "control mode is bang-bang";
    case AUTOTUNE_AZ_EXCL_NO_RELAY: return "no relay assigned";
    case AUTOTUNE_AZ_EXCL_TC_COUNT: return "needs exactly one thermocouple";
    }
    return "excluded";
}

/* ---- schedule and estimate (plan section 2.1, Q9) ------------------------------------------------------------ */

typedef struct {
    float rate;      /* ramp rate, C/h */
    float candle_rate;
    float t_cp;
    bool  candle;    /* candle ran (the coldest tuned zone starts below 120 C) */
    bool  cp;        /* checkpoint hold present */
} az_sched_t;

float autotune_az_ramp_rate_c_per_hr(float max_ramp_c_per_hr)
{
    float r = AUTOTUNE_AZ_RAMP_RATE_C_PER_HR;
    if (max_ramp_c_per_hr > 0.0f && max_ramp_c_per_hr < r) r = max_ramp_c_per_hr;
    return r < 1.0f ? 1.0f : r;
}

static void az_sched(az_sched_t *s, float start_c, float t_test_c, float max_ramp_c_per_hr)
{
    s->rate = autotune_az_ramp_rate_c_per_hr(max_ramp_c_per_hr);
    s->candle_rate = s->rate < AUTOTUNE_AZ_CANDLE_RATE_C_PER_HR ? s->rate : AUTOTUNE_AZ_CANDLE_RATE_C_PER_HR;
    s->candle = start_c < AUTOTUNE_AZ_CANDLE_TARGET_C;
    s->t_cp = start_c + AUTOTUNE_AZ_CP_FRACTION * (t_test_c - start_c);
    float base = s->candle ? AUTOTUNE_AZ_CANDLE_TARGET_C : start_c;
    s->cp = (s->t_cp - base) >= AUTOTUNE_AZ_CP_SKIP_MARGIN_C;
}

float autotune_az_estimate_s(float start_c, float t_test_c, float max_ramp_c_per_hr)
{
    az_sched_t s;
    az_sched(&s, start_c, t_test_c, max_ramp_c_per_hr);
    float t = 0.0f;
    float at = start_c;
    if (s.candle) {
        t += (AUTOTUNE_AZ_CANDLE_TARGET_C - start_c) / s.candle_rate * 3600.0f + AUTOTUNE_AZ_CANDLE_HOLD_S;
        at = AUTOTUNE_AZ_CANDLE_TARGET_C;
    }
    if (s.cp) {
        t += (s.t_cp - at) / s.rate * 3600.0f + AUTOTUNE_AZ_CP_HOLD_EXPECTED_S;
        at = s.t_cp;
    }
    if (t_test_c > at) t += (t_test_c - at) / s.rate * 3600.0f;
    return t + AUTOTUNE_AZ_DWELL_EXPECTED_S + AUTOTUNE_AZ_RELAY_EXPECTED_S;
}

/* ---- refusal helpers (each its own frame) -------------------------------------------------------------------- */

static AZ_NOINLINE void az_refuse_no_zone(const autotune_az_set_t *set, char *err_msg, size_t err_cap)
{
    if (!err_msg || err_cap == 0) return;
    size_t n = (size_t)snprintf(err_msg, err_cap, "no zone can be tuned:");
    for (uint8_t z = 0; z < set->zone_count && n < err_cap; z++) {
        n += (size_t)snprintf(err_msg + n, err_cap - n, " zone %u %s;", (unsigned)z, autotune_az_excl_str(set->reason[z]));
    }
}

/* Lowest tuned max_temp_c ("the kiln max", not the Pico ceiling) and the smallest configured max_ramp (0 = none). */
static AZ_NOINLINE bool az_limits(uint8_t mask, float *kiln_max_c, uint8_t *kiln_max_zone, float *max_ramp, char *err_msg,
                                  size_t err_cap)
{
    *kiln_max_c = 0.0f;
    *max_ramp = 0.0f;
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        if (!(mask & (1u << z))) continue;
        float mx = 0.0f, mn = 0.0f;
        zones_config_get_temp_limits(z, &mx, &mn);
        if (!(mx > 0.0f)) {
            if (err_msg) snprintf(err_msg, err_cap, "zone %u has no max_temp_c configured -- cannot size the run", (unsigned)z);
            return false;
        }
        if (*kiln_max_c == 0.0f || mx < *kiln_max_c) {
            *kiln_max_c = mx;
            *kiln_max_zone = z;
        }
        float r = 0.0f;
        if (zones_config_get_max_ramp(z, &r) && r > 0.0f && (*max_ramp == 0.0f || r < *max_ramp)) *max_ramp = r;
    }
    return true;
}

static AZ_NOINLINE bool az_check_t_test(float t_test_c, float kiln_max_c, uint8_t zone, char *err_msg, size_t err_cap)
{
    if (!(t_test_c <= kiln_max_c)) {
        if (err_msg) {
            unit_pref_t up = unit_pref_get();
            snprintf(err_msg, err_cap, "T_test %.1f%s is above the kiln maximum %.1f%s (zone %u max_temp_c)",
                     (double)unit_pref_convert(t_test_c, up, UNIT_PREF_KIND_ABSOLUTE), unit_pref_suffix(up),
                     (double)unit_pref_convert(kiln_max_c, up, UNIT_PREF_KIND_ABSOLUTE), unit_pref_suffix(up), (unsigned)zone);
        }
        return false;
    }
    return true;
}

/* Reads every tuned zone once: returns the coldest reading in *start_c; refuses a zone with no valid reading or one at
 * or above T_test - 100 C (Q19). */
static AZ_NOINLINE bool az_check_readings(uint8_t mask, float t_test_c, float *start_c, char *err_msg, size_t err_cap)
{
    ThermoChannelSnapshot snap;
    thermo_channels_read(s_at.thermo_bus, &snap);
    float coldest = INFINITY;
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        if (!(mask & (1u << z))) continue;
        uint8_t tmask = 0;
        bool ok = false;
        float c = NAN;
        if (zones_config_get_thermo_mask(z, &tmask)) {
            c = thermo_combine(snap.raw_c, snap.ok, THERMO_SNAPSHOT_CHANNELS, tmask, &ok);
        }
        if (!ok || isnan(c)) {
            if (err_msg) snprintf(err_msg, err_cap, "zone %u has no valid thermocouple reading", (unsigned)z);
            return false;
        }
        c = zones_config_apply_cal(z, c);
        if (c >= t_test_c - AUTOTUNE_AZ_T_TEST_MARGIN_C) {
            if (err_msg) {
                unit_pref_t up = unit_pref_get();
                snprintf(err_msg, err_cap, "zone %u reads %.1f%s, at or above T_test - %.0f%s (%.1f%s): let it cool or lower T_test",
                         (unsigned)z, (double)unit_pref_convert(c, up, UNIT_PREF_KIND_ABSOLUTE), unit_pref_suffix(up),
                         (double)unit_pref_convert(AUTOTUNE_AZ_T_TEST_MARGIN_C, up, UNIT_PREF_KIND_RATE), unit_pref_suffix(up),
                         (double)unit_pref_convert(t_test_c - AUTOTUNE_AZ_T_TEST_MARGIN_C, up, UNIT_PREF_KIND_ABSOLUTE),
                         unit_pref_suffix(up));
            }
            return false;
        }
        if (c < coldest) coldest = c;
    }
    *start_c = coldest;
    return true;
}

/* The enabled S8 rate limit in C/min from the ESP's cache of param 0x0204; 0 when unset, disabled or unreadable. */
static AZ_NOINLINE float az_s8_limit_c_per_min(void)
{
    size_t count = safety_cfg_store_param_count();
    for (size_t i = 0; i < count; i++) {
        safety_cfg_param_t p;
        if (!safety_cfg_store_get_by_index(i, &p) || p.param_id != 0x0204) continue;
        if (!p.set || !isfinite(p.value.f32_val) || !(p.value.f32_val > 0.0f)) return 0.0f;
        return p.value.f32_val;
    }
    return 0.0f;
}

static AZ_NOINLINE bool az_check_rate(float start_c, float t_test_c, float max_ramp, char *err_msg, size_t err_cap)
{
    float lim = az_s8_limit_c_per_min();
    if (!(lim > 0.0f)) return true;
    az_sched_t s;
    az_sched(&s, start_c, t_test_c, max_ramp);
    float cmd = s.rate;
    if (s.candle && s.candle_rate > cmd) cmd = s.candle_rate;
    float cmd_min = cmd / 60.0f;
    if (cmd_min > AUTOTUNE_AZ_S8_MARGIN * lim) {
        if (err_msg) {
            unit_pref_t up = unit_pref_get();
            snprintf(err_msg, err_cap, "bring-up ramp %.2f %s/min is over %.1f x the S8 rate limit %.2f %s/min",
                     (double)unit_pref_convert(cmd_min, up, UNIT_PREF_KIND_RATE), unit_pref_suffix(up),
                     (double)AUTOTUNE_AZ_S8_MARGIN, (double)unit_pref_convert(lim, up, UNIT_PREF_KIND_RATE),
                     unit_pref_suffix(up));
        }
        return false;
    }
    return true;
}

/* profile_feasibility on the bring-up legs, per tuned zone. UNKNOWN (no model yet) is never a refusal. */
static AZ_NOINLINE bool az_check_feasibility(uint8_t mask, float start_c, float t_test_c, float max_ramp, char *err_msg,
                                             size_t err_cap)
{
    az_sched_t s;
    az_sched(&s, start_c, t_test_c, max_ramp);
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        if (!(mask & (1u << z))) continue;
        float at = start_c;
        for (uint8_t leg = 0; leg < 3u; leg++) {
            profile_segment_t seg;
            memset(&seg, 0, sizeof(seg));
            if (leg == 0u) {
                if (!s.candle) continue;
                seg.target_c = AUTOTUNE_AZ_CANDLE_TARGET_C;
                seg.ramp_c_per_hr = s.candle_rate;
            } else if (leg == 1u) {
                if (!s.cp) continue;
                seg.target_c = s.t_cp;
                seg.ramp_c_per_hr = s.rate;
            } else {
                seg.target_c = t_test_c;
                seg.ramp_c_per_hr = s.rate;
            }
            profile_seg_verdict_t v = profile_feasibility_segment_in_mask(z, mask, at, &seg);
            if (v == PROFILE_SEG_TOO_FAST || v == PROFILE_SEG_UNREACHABLE) {
                if (err_msg) {
                    unit_pref_t up = unit_pref_get();
                    snprintf(err_msg, err_cap, "zone %u cannot follow the bring-up schedule: the leg to %.0f%s is %s",
                             (unsigned)z, (double)unit_pref_convert(seg.target_c, up, UNIT_PREF_KIND_ABSOLUTE),
                             unit_pref_suffix(up), profile_feasibility_verdict_str(v));
                }
                return false;
            }
            at = seg.target_c;
        }
    }
    return true;
}

static AZ_NOINLINE bool az_check_idle(char *err_msg, size_t err_cap)
{
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    bool running = state_is_running(s_at.state);
    uint8_t zone = s_at.zone_index;
    bool reserved = s_at.external_write_reserved;
    xSemaphoreGive(s_at.lock);
    if (running) {
        if (err_msg) snprintf(err_msg, err_cap, "autotune already running on zone %u", (unsigned)zone);
        return false;
    }
    if (reserved) {
        if (err_msg) snprintf(err_msg, err_cap, "a gain write is in progress");
        return false;
    }
    return true;
}

/* ---- entry --------------------------------------------------------------------------------------------------- */

bool autotune_engine_run_all(float t_test_c, char *err_msg, size_t err_cap)
{
    autotune_az_set_t set;
    autotune_az_tuned_set(&set);
    if (set.tuned_mask == 0u) {
        az_refuse_no_zone(&set, err_msg, err_cap);
        return false;
    }
    uint8_t first = 0;
    while (!(set.tuned_mask & (1u << first))) first++;
    if (!autotune_prestart_global_checks(first, err_msg, err_cap)) return false;
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        if ((set.tuned_mask & (1u << z)) && !autotune_prestart_zone_checks(z, err_msg, err_cap)) return false;
    }
    if (!az_check_idle(err_msg, err_cap)) return false;

    float kiln_max = 0.0f, max_ramp = 0.0f, start_c = 0.0f;
    uint8_t kiln_max_zone = first;
    if (!az_limits(set.tuned_mask, &kiln_max, &kiln_max_zone, &max_ramp, err_msg, err_cap)) return false;
    if (isnan(t_test_c)) {
        if (err_msg) snprintf(err_msg, err_cap, "T_test is not a number");
        return false;
    }
    if (t_test_c == 0.0f) t_test_c = AUTOTUNE_AZ_T_TEST_DEFAULT_FRACTION * kiln_max; /* only exactly 0 means default */
    if (!(t_test_c > 0.0f)) {
        if (err_msg) snprintf(err_msg, err_cap, "T_test must be positive (0 selects the default)");
        return false;
    }
    if (!az_check_t_test(t_test_c, kiln_max, kiln_max_zone, err_msg, err_cap)) return false;
    if (!az_check_readings(set.tuned_mask, t_test_c, &start_c, err_msg, err_cap)) return false;

    float est_s = autotune_az_estimate_s(start_c, t_test_c, max_ramp);
    if (est_s > AUTOTUNE_AZ_RUN_CAP_S) {
        if (err_msg) {
            snprintf(err_msg, err_cap,
                     "expected run time %.1f h is over the %.0f h limit: lower T_test or the dwell, or skip the relay",
                     (double)(est_s / 3600.0f), (double)(AUTOTUNE_AZ_RUN_CAP_S / 3600.0f));
        }
        return false;
    }
    if (!az_check_feasibility(set.tuned_mask, start_c, t_test_c, max_ramp, err_msg, err_cap)) return false;
    if (!az_check_rate(start_c, t_test_c, max_ramp, err_msg, err_cap)) return false;

    if (err_msg) snprintf(err_msg, err_cap, "all-zones autotune is not available yet");
    return false;
}
