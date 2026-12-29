#include "autotune_engine_internal.h"
#include "persist_scratch.h"
#include "profile_feasibility.h"
#include "safety_cfg_store.h"
#include "thermo_channel_read.h"
#include "thermo_combine.h"
#include "unit_pref.h"
#include "autotune_boot_pi.h"

/* All-zones (M1) autotune, E3f skeleton (docs/AUTOTUNE_ALL_ZONES.md, "E3 split"): the tuned set, the start estimate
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

uint32_t autotune_az_zone_sig(uint8_t z)
{
    uint8_t rmask = 0, tmask = 0;
    zone_control_mode_t mode = ZONE_CONTROL_MODE_OFF;
    (void)zones_config_get_relay_mask(z, &rmask);
    (void)zones_config_get_thermo_mask(z, &tmask);
    (void)zones_config_get_control_mode(z, &mode);
    /* E6b: PID <-> PID_FUZZY is the same tunable class (a fuzzy edit never invalidates a result); any other mode change is a rewire */
    const uint32_t mode_class = (mode == ZONE_CONTROL_MODE_PID || mode == ZONE_CONTROL_MODE_PID_FUZZY) ? 0x40u : ((uint32_t)mode & 0x3Fu);
    const uint32_t kind = (zone_is_on_off(z) ? 1u : 0u) | (zone_is_monitor_only(z) ? 2u : 0u);
    return (uint32_t)rmask | ((uint32_t)tmask << 8) | (mode_class << 16) | (kind << 22) | 0x80000000u;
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

/* ---- refusal helper for an empty tuned set ---- */

static AZ_NOINLINE void az_refuse_no_zone(const autotune_az_set_t *set, char *err_msg, size_t err_cap)
{
    if (!err_msg || err_cap == 0) return;
    size_t n = (size_t)snprintf(err_msg, err_cap, "no zone can be tuned:");
    for (uint8_t z = 0; z < set->zone_count && n < err_cap; z++) {
        n += (size_t)snprintf(err_msg + n, err_cap - n, " zone %u %s;", (unsigned)z + 1u, autotune_az_excl_str(set->reason[z]));
    }
}

/* The host drive of the setup wizard (tools/wizdrive) builds only the tuned set and its refusal text above this line, to run the real
 * exclusion rule behind the real start handler; no firmware build defines AZ_TUNED_SET_ONLY. */
#ifndef AZ_TUNED_SET_ONLY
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
    /* The wizard's maximum ramp rate (the smallest tuned zone's), clamped to 600 C/h (the kiln never ramps faster in an autotune); 150 C/h when it is absent or implausible (NaN, <= 0, over 1000 C/h). */
    float r = AUTOTUNE_AZ_RAMP_RATE_C_PER_HR;
    if (max_ramp_c_per_hr > 0.0f && max_ramp_c_per_hr <= AUTOTUNE_AZ_RAMP_RATE_IMPLAUSIBLE_C_PER_HR) r = max_ramp_c_per_hr > AUTOTUNE_AZ_RAMP_RATE_MAX_C_PER_HR ? AUTOTUNE_AZ_RAMP_RATE_MAX_C_PER_HR : max_ramp_c_per_hr;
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

/* The start refusal: the estimate is over the cap by MORE than the slack (exactly cap + slack is accepted). */
bool autotune_az_start_refused(float est_s)
{
    return est_s - AUTOTUNE_AZ_ESTIMATE_SLACK_S > AUTOTUNE_AZ_RUN_CAP_S;
}

float autotune_az_estimate_best_case_s(float start_c, float t_test_c, float max_ramp_c_per_hr)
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
        t += (s.t_cp - at) / fminf(s.rate, AUTOTUNE_AZ_RAMP_ATTAIN_C_PER_HR) * 3600.0f + AUTOTUNE_AZ_CP_HOLD_EXPECTED_S;
        at = s.t_cp;
    }
    if (t_test_c > at) {   /* the climb at the attainable rate, the last AUTOTUNE_AZ_ARRIVAL_BAND_C of it at no more than the arrival rate */
        const float rc = fminf(s.rate, AUTOTUNE_AZ_CLIMB_ATTAIN_C_PER_HR);
        const float bulk_end = fmaxf(at, t_test_c - AUTOTUNE_AZ_ARRIVAL_BAND_C);
        t += (bulk_end - at) / rc * 3600.0f + (t_test_c - bulk_end) / fminf(rc, AUTOTUNE_AZ_ARRIVAL_RATE_C_PER_HR) * 3600.0f;
    }
    return t + AUTOTUNE_AZ_SETTLE_EXPECTED_S + AUTOTUNE_AZ_DWELL_EXPECTED_S + AUTOTUNE_AZ_RELAY_EXPECTED_S;
}

/* ATEST (docs/sim/SIZEPOW_STUDY.md question 3): the honest estimate. Fitted on the 83 main-grid sim runs that ran their course (owner kiln 197 L, 10.5 kW,
 * 1300 C, wizard ramp 300 C/h). This firmware function scored against the current dev sim outcomes (atswing rows substituted, 1290 C rows excluded,
 * 102 runs): mean error -0.07 h, mean absolute 1.32 h (docs/sim/SIZEPOW_STUDY.md). Blind to kiln mass: a kiln 2 to 3 times slower than the fit kiln is
 * still under-estimated. Never more optimistic than the best case and never above AUTOTUNE_AZ_FIT_MAX_S. An unknown first-heat rate (size or power not
 * entered) uses AUTOTUNE_AZ_FIT_DEFAULT_CPM, the rate of every plant the fit was made on; only an unknown or invalid kiln maximum falls back to the
 * best case. Pure: no allocation, floats only (httpd stack). */
float autotune_az_estimate_s(float start_c, float t_test_c, float max_ramp_c_per_hr, float kiln_max_c, float first_heat_cpm)
{
    const float bc = autotune_az_estimate_best_case_s(start_c, t_test_c, max_ramp_c_per_hr);
    if (!(kiln_max_c > 20.0f) || !isfinite(kiln_max_c) || !isfinite(start_c) || !isfinite(t_test_c)) return bc;
    if (!(first_heat_cpm > 0.0f) || !isfinite(first_heat_cpm)) first_heat_cpm = AUTOTUNE_AZ_FIT_DEFAULT_CPM;
    az_sched_t s;
    az_sched(&s, start_c, t_test_c, max_ramp_c_per_hr);
    const float rate = fminf(s.rate, AUTOTUNE_AZ_FIT_RAMP_CAP_C_PER_HR);
    float t = 0.0f;
    float at = start_c;
    if (s.candle) {
        t += (AUTOTUNE_AZ_CANDLE_TARGET_C - start_c) / s.candle_rate * 3600.0f + AUTOTUNE_AZ_CANDLE_HOLD_S;
        at = AUTOTUNE_AZ_CANDLE_TARGET_C;
    }
    const float span = kiln_max_c - 20.0f;
    const float cp_end = s.cp ? s.t_cp : at;
    float x = at;
    for (int leg = 0; leg < 3; leg++) { /* 0: to the checkpoint, 1: the climb in 5 C steps, 2: the closed arrival step. Every leg follows the same net-rate limit. */
        float stop;
        if (leg == 0) stop = cp_end;
        else if (leg == 1) stop = fmaxf(cp_end, t_test_c - AUTOTUNE_AZ_FIT_ARRIVAL_C);
        else stop = t_test_c;
        while (x < stop) { /* at most 300 steps in all */
            const float step = leg == 2 ? stop - x : fminf(5.0f, stop - x);
            const float q = AUTOTUNE_AZ_FIT_DMAX * (x - 20.0f) / span; /* heat loss as a fraction of the rated power */
            const float net = fmaxf(first_heat_cpm * 60.0f * (1.0f - q), AUTOTUNE_AZ_FIT_NET_MIN_C_PER_HR);
            float r = fminf(rate, AUTOTUNE_AZ_FIT_CLIMB_NET_FRAC * net);
            if (leg == 2) r = fminf(r, AUTOTUNE_AZ_FIT_ARRIVAL_RATE_C_PER_HR);
            t += step / r * 3600.0f;
            x += step;
        }
        if (leg == 0 && s.cp) t += AUTOTUNE_AZ_CP_HOLD_EXPECTED_S;
    }
    const float tau_s = 60.0f * span / (first_heat_cpm * AUTOTUNE_AZ_FIT_DMAX);
    float fit = t + AUTOTUNE_AZ_FIT_TAU_FRAC * tau_s;
    if (!isfinite(fit)) return bc;
    fit = fminf(fit, AUTOTUNE_AZ_FIT_MAX_S);
    return fmaxf(fit, bc);
}

float autotune_az_predicted_total_s(float est_s, uint32_t relay_need_s)
{
    const float base = est_s - AUTOTUNE_AZ_RELAY_EXPECTED_S;
    return (base > 0.0f ? base : 0.0f) + (float)relay_need_s;
}

/* Append text / an unsigned number without libc: a snprintf call here is visited first by the httpd call-graph walker and
 * re-orders its memoised cycle cuts, adding ~450 B to autotune_start_post_handler (measured 5008 vs 4560 B). */
static size_t az_w_str(char *o, size_t cap, size_t n, const char *s)
{
    while (*s && n + 1u < cap) o[n++] = *s++;
    o[n] = '\0';
    return n;
}
static size_t az_w_uint(char *o, size_t cap, size_t n, unsigned v)
{
    char t[12];
    size_t k = 0;
    do { t[k++] = (char)('0' + v % 10u); v /= 10u; } while (v && k < sizeof t);
    while (k && n + 1u < cap) o[n++] = t[--k];
    o[n] = '\0';
    return n;
}

bool autotune_az_start_warning(float total_s, char *out, size_t cap)
{
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (!(total_s >= AUTOTUNE_AZ_WARN_FRAC * AUTOTUNE_AZ_RUN_CAP_S)) return false;
    const unsigned tenths = (unsigned)(total_s / 360.0f + 0.5f);
    /* Conditional wording (ATEST): the estimate cannot see kiln mass, and on current dev a fit-plant kiln completes at 1200 and 1220 C while a kiln 1.5 times heavier mostly does not. */
    if (total_s > AUTOTUNE_AZ_RUN_CAP_S) { /* over the cap (the start allows up to AUTOTUNE_AZ_ESTIMATE_SLACK_S of it) */
        size_t n = az_w_str(out, cap, 0u, "Predicted run time up to ");
        n = az_w_uint(out, cap, n, tenths / 10u);
        n = az_w_str(out, cap, n, ".");
        n = az_w_uint(out, cap, n, tenths % 10u);
        n = az_w_str(out, cap, n, " h is over the ");
        n = az_w_uint(out, cap, n, (unsigned)(AUTOTUNE_AZ_RUN_CAP_S / 3600.0f));
        (void)az_w_str(out, cap, n, " h limit: this level will probably not finish on this kiln, and a run that does not finish stores nothing. A lower test temperature is more likely to give a result.");
        return true;
    }
    size_t n = az_w_str(out, cap, 0u, "Predicted run time is up to ");
    n = az_w_uint(out, cap, n, tenths / 10u);
    n = az_w_str(out, cap, n, ".");
    n = az_w_uint(out, cap, n, tenths % 10u);
    n = az_w_str(out, cap, n, " h of the ");
    n = az_w_uint(out, cap, n, (unsigned)(AUTOTUNE_AZ_RUN_CAP_S / 3600.0f));
    (void)az_w_str(out, cap, n, " h limit. If this kiln heats slower than expected the run may not finish, and a run that does not finish stores nothing. A lower test temperature leaves more margin.");
    return true;
}

/* ---- refusal helpers (each its own frame) -------------------------------------------------------------------- */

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
            if (err_msg) snprintf(err_msg, err_cap, "zone %u has no max_temp_c configured -- cannot size the run", (unsigned)z + 1u);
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

/* atpage: the highest stated test temperature as the owner sees it (message here, hint on the zones page: ONE rule, floor to a whole degree in the
 * user's unit). Typing this number back must be accepted and one whole display degree more must not be. The 0.005 degree is float slop for a
 * limit that is a whole degree in F (kiln max entered in F, stored as a float C): it can read 2312.99998. */
static float az_limit_shown(float limit_c, unit_pref_t up)
{
    return floorf(unit_pref_convert(limit_c, up, UNIT_PREF_KIND_ABSOLUTE) + 0.005f);
}

static AZ_NOINLINE bool az_check_t_test(float t_test_c, float kiln_max_c, uint8_t zone, bool defaulted, char *err_msg, size_t err_cap)
{
    const char *why = NULL;
    if (!(t_test_c <= kiln_max_c)) why = "above";
    else if (!defaulted && t_test_c > kiln_max_c - AUTOTUNE_AZ_T_TEST_KILN_MARGIN_C + AUTOTUNE_AZ_T_TEST_KILN_MARGIN_TOL_C) why = "too close to";
    if (!why) return true;
    if (err_msg) {
        unit_pref_t up = unit_pref_get();
        snprintf(err_msg, err_cap, "Test temperature %.0f %s is %s the kiln maximum %.0f %s (zone %u). The highest allowed is %.0f %s.",
                 (double)unit_pref_convert(t_test_c, up, UNIT_PREF_KIND_ABSOLUTE), unit_pref_suffix(up), why,
                 (double)unit_pref_convert(kiln_max_c, up, UNIT_PREF_KIND_ABSOLUTE), unit_pref_suffix(up), (unsigned)zone + 1u,
                 (double)az_limit_shown(kiln_max_c - AUTOTUNE_AZ_T_TEST_KILN_MARGIN_C, up), unit_pref_suffix(up));
    }
    return false;
}

/* Reads every tuned zone once: returns the coldest reading in *start_c; refuses a zone with no valid reading or one at
 * or above T_test - 100 C (Q19). */
static bool s_az_long_warmup; /* ATCANDLE1: the warm-up choice of the start in progress (set by autotune_engine_run_all_opt, read by az_launch) */
static float s_az_start_hot_c; /* the hottest tuned zone's start reading, set by az_check_readings, read by az_launch (the same start call) */
static AZ_NOINLINE bool az_check_readings(uint8_t mask, float t_test_c, float *start_c, float *amb_c, char *err_msg, size_t err_cap)
{
    ThermoChannelSnapshot snap;
    thermo_channels_read_live(s_at.thermo_bus, &snap); /* tcdrop M3: a start gate reads LIVE (never the hold) */
    float coldest = INFINITY, hottest = -INFINITY;
    float cj_sum = 0.0f;
    unsigned cj_n = 0;
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        if (!(mask & (1u << z))) continue;
        uint8_t tmask = 0;
        bool ok = false;
        float c = NAN;
        if (zones_config_get_thermo_mask(z, &tmask)) {
            c = thermo_combine(snap.raw_c, snap.ok, THERMO_SNAPSHOT_CHANNELS, tmask, &ok);
        }
        if (!ok || isnan(c)) {
            if (err_msg) snprintf(err_msg, err_cap, "zone %u has no valid thermocouple reading", (unsigned)z + 1u);
            return false;
        }
        c = zones_config_apply_cal(z, c);
        for (uint8_t ch = 0; ch < THERMO_SNAPSHOT_CHANNELS; ch++) { /* T_amb = the cold junction of the zone's thermocouple (plan: gb T_amb) */
            if ((tmask & (1u << ch)) && isfinite(snap.cj_c[ch])) {
                cj_sum += snap.cj_c[ch];
                cj_n++;
            }
        }
        if (c >= t_test_c - AUTOTUNE_AZ_T_TEST_MARGIN_C) {
            if (err_msg) {
                unit_pref_t up = unit_pref_get();
                snprintf(err_msg, err_cap, "zone %u reads %.1f%s, at or above T_test - %.0f%s (%.1f%s): let it cool or lower T_test",
                         (unsigned)z + 1u, (double)unit_pref_convert(c, up, UNIT_PREF_KIND_ABSOLUTE), unit_pref_suffix(up),
                         (double)unit_pref_convert(AUTOTUNE_AZ_T_TEST_MARGIN_C, up, UNIT_PREF_KIND_RATE), unit_pref_suffix(up),
                         (double)unit_pref_convert(t_test_c - AUTOTUNE_AZ_T_TEST_MARGIN_C, up, UNIT_PREF_KIND_ABSOLUTE),
                         unit_pref_suffix(up));
            }
            return false;
        }
        if (c < coldest) coldest = c;
        if (c > hottest) hottest = c;
    }
    /* ATWIN M4: the guard 8 start check (zones too far apart) runs in profile_executor_run() for this start too (profile_executor_run_autotune), behind its "already running" and "guard latched" refusals. */
    *start_c = coldest;
    s_az_start_hot_c = hottest;
    *amb_c = cj_n ? cj_sum / (float)cj_n : AUTOTUNE_FALLBACK_AMBIENT_C;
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

/* The autotune ramp is clamped to what the Pico's S8 rate guard allows (AUTOTUNE_AZ_S8_MARGIN x its limit) instead of refusing the start: the guard stays protected because the
 * commanded ramp (and the candle, which is never faster than the ramp) can no longer exceed it. Returns the max_ramp to plan with (the caller's when S8 is off or not binding). */
static AZ_NOINLINE float az_clamp_ramp_to_s8(float max_ramp)
{
    const float lim = az_s8_limit_c_per_min();
    if (!(lim > 0.0f)) return max_ramp;
    const float allowed = AUTOTUNE_AZ_S8_MARGIN * lim * 60.0f; /* C/h */
    return autotune_az_ramp_rate_c_per_hr(max_ramp) > allowed ? (allowed < 1.0f ? 1.0f : allowed) : max_ramp;
}

/* profile_feasibility on the bring-up legs, per tuned zone. Never a refusal: the stored model may be stale or a test fixture,
 * and only the tune can replace it. UNKNOWN (no model yet) is silent. Reports the worst failing leg: UNREACHABLE over TOO_FAST,
 * the T_test leg on a tie, the lowest zone on a further tie, plus how many other zones fail. */
typedef struct {
    uint8_t zone;
    uint8_t others;
    bool unreachable;
    float target_c;
} az_model_warn_t;

static AZ_NOINLINE bool az_check_feasibility(uint8_t mask, float start_c, float t_test_c, float max_ramp, az_model_warn_t *w)
{
    az_sched_t s;
    az_sched(&s, start_c, t_test_c, max_ramp);
    int best = 0;
    uint8_t failing = 0u;
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        if (!(mask & (1u << z))) continue;
        float at = start_c;
        bool zone_fails = false;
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
                zone_fails = true;
                const int score = (v == PROFILE_SEG_UNREACHABLE ? 2 : 0) * 2 + (leg == 2u ? 1 : 0) + 1;
                if (score > best) {
                    best = score;
                    w->zone = z;
                    w->unreachable = (v == PROFILE_SEG_UNREACHABLE);
                    w->target_c = seg.target_c;
                }
            }
            at = seg.target_c;
        }
        if (zone_fails) failing++;
    }
    w->others = failing > 0u ? (uint8_t)(failing - 1u) : 0u;
    return best > 0;
}

/* Write the stored-model warning at the start of the slot (a sentence, ends with a period), no libc (httpd walker order). Returns its length. */
static AZ_NOINLINE size_t az_write_model_warning(char *out, size_t cap, const az_model_warn_t *w)
{
    unit_pref_t up = unit_pref_get();
    float t = unit_pref_convert(w->target_c, up, UNIT_PREF_KIND_ABSOLUTE);
    size_t n = az_w_str(out, cap, 0u, "The stored model says zone ");
    n = az_w_uint(out, cap, n, (unsigned)w->zone + 1u);
    n = az_w_str(out, cap, n, w->unreachable ? " cannot reach " : " cannot keep up with the bring-up schedule to ");
    n = az_w_uint(out, cap, n, t > 0.0f ? (unsigned)(t + 0.5f) : 0u);
    n = az_w_str(out, cap, n, unit_pref_suffix(up));
    if (w->unreachable) n = az_w_str(out, cap, n, " on the bring-up schedule");
    if (w->others) {
        n = az_w_str(out, cap, n, " (");
        n = az_w_uint(out, cap, n, (unsigned)w->others);
        n = az_w_str(out, cap, n, w->others == 1u ? " more zone)" : " more zones)");
    }
    return az_w_str(out, cap, n, "; the tune measures the real kiln and replaces it.");
}

/* ---- First heat limit (docs/sim/WIZSIZE_STUDY.md): the kiln's expected full-power rate from its entered size and power ---- */
#define AZ_PARAM_MAINS_VOLTAGE_V ((uint16_t)0x030Eu)  /* Pico mains_voltage_v */
#define AZ_PARAM_MAX_EXPECTED_POWER_W ((uint16_t)0x0319u) /* Pico whole-kiln nameplate power */

/* A float parameter of the safety processor's committed-parameter cache; false when absent or never set. */
static AZ_NOINLINE bool az_committed_f32(uint16_t param_id, float *out)
{
    const size_t count = safety_cfg_store_param_count();
    for (size_t i = 0; i < count; i++) {
        safety_cfg_param_t row;
        memset(&row, 0, sizeof(row));
        if (!safety_cfg_store_get_by_index(i, &row) || row.param_id != param_id) continue;
        if (!row.set) return false;
        *out = row.value.f32_val;
        return true;
    }
    return false;
}

/* The whole-kiln heating power in watts, 0 = unknown. First source that exists wins: (1) the sum of every zone's own power when
 * all zones have one; (2) the safety processor's whole-kiln nameplate. There is no mains x stored-current source: the stored normal
 * current is not trusted (owner 2026-12-20). Used for this estimate only, never for a trip or a ratio check. */
static AZ_NOINLINE float az_kiln_power_w(void)
{
    float sum_w = 0.0f;
    bool all_set = true;
    const uint8_t n = zones_config_get_thermo_count();
    for (uint8_t z = 0; z < n; z++) {
        float w = 0.0f;
        if (!zones_config_get_coil_power_w(z, &w) || !(w > 0.0f)) { all_set = false; break; }
        sum_w += w;
    }
    if (n > 0u && all_set && sum_w > 0.0f) return sum_w;
    float p = 0.0f;
    if (az_committed_f32(AZ_PARAM_MAX_EXPECTED_POWER_W, &p) && isfinite(p) && p > 0.0f) return p;
    return 0.0f; /* no mains x stored-normal-current source: the stored normal current is not trusted (owner 2026-12-20) */
}

/* The estimated first-heat rate (C/min); 0 = unknown (no size, or no power): the limit is off, today's behaviour. */
static AZ_NOINLINE float az_first_heat_rate_cpm(void)
{
    const uint16_t dl = zones_config_get_kiln_volume_dl();
    if (dl == 0u) return 0.0f;
    return boot_pi_expected_rate_cpm(az_kiln_power_w(), (float)dl);
}
static float s_az_first_heat_rate_cpm; /* of the run just launched, for the start warning */

/* The first-heat sentence (only when the limit applies): plain words, not a refusal; the rate is shown in the selected unit. */
static AZ_NOINLINE void az_append_first_heat_note(char *out, size_t cap)
{
    const float rate = s_az_first_heat_rate_cpm;
    if (!(rate > BOOT_PI_FH_GATE_CPM)) return;
    size_t n = strnlen(out, cap);
    if (n > 0u && n + 2u < cap) out[n++] = ' ';
    const unit_pref_t up = unit_pref_get();
    const float shown = unit_pref_convert(rate, up, UNIT_PREF_KIND_RATE);
    n = az_w_str(out, cap, n, "This kiln looks small and fast for its heater power (about ");
    n = az_w_uint(out, cap, n, shown > 0.0f ? (unsigned)(shown + 0.5f) : 0u);
    n = az_w_str(out, cap, n, up == UNIT_PREF_FAHRENHEIT ? " F" : " C");
    n = az_w_str(out, cap, n, " per minute expected). To avoid heating too hard before the controller has seen the kiln respond, the first heating is done in short pulses. The first step takes a few minutes longer.");
    (void)n;
}

/* ATWIN (review 1, MEDIUM 1): a heater timing whose smallest rendering pulse is bigger than the usual cold cap (the first heating then runs at a stronger duty) works, but in the host sim a run with it often ends
 * with nothing the operator can save (the relay step is cut short or the dwell does not fit); the user is told at the start, in plain words (the heater settings themselves are not touched). Only the first such zone is named. */
static AZ_NOINLINE void az_append_window_note(uint8_t mask, char *out, size_t cap)
{
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        if (!(mask & (1u << z))) continue;
        float w_ms = 0.0f, on_ms = 0.0f, off_ms = 0.0f;
        (void)zones_config_get_heater_cfg(z, &w_ms, &on_ms, &off_ms); /* a failed read leaves 0: the default window, nothing to tell */
        const float win = (w_ms > 0.0f) ? w_ms : (float)HEATER_DEFAULT_WINDOW_MS;
        const float on = (on_ms > 10000.0f) ? on_ms : 10000.0f; /* heater_output.c: HEATER_MIN_ON_MS_FLOOR */
        if (!((on + 1.0f) / win > BOOT_PI_COLD_CAP)) continue; /* the usual 0.17 cold cap renders: 60 s / 10 s, the long windows */
        size_t n = strnlen(out, cap);
        if (n > 0u && n + 2u < cap) out[n++] = ' ';
        n = az_w_str(out, cap, n, "Zone ");
        n = az_w_uint(out, cap, n, (unsigned)z + 1u);
        n = az_w_str(out, cap, n, " has a heater window of ");
        n = az_w_uint(out, cap, n, (unsigned)(win / 1000.0f + 0.5f));
        n = az_w_str(out, cap, n, " s and a shortest on-time of ");
        n = az_w_uint(out, cap, n, (unsigned)(on / 1000.0f + 0.5f));
        n = az_w_str(out, cap, n, " s. With such a timing the autotune often ends without a result you can save, because the first heating has to start harder. A 60 s window with a 10 s shortest on-time (zones page) gives the best chance of a result.");
        (void)n;
        return;
    }
}

/* After a successful launch: the text slot gets the stored-model warning first, then the AT-FIT 85 % text (each a sentence; empty when
 * neither applies). The feasibility check is pure, so it runs here (after the launch) and its result struct is not in the start path's
 * frame during the launch descent (httpd stack). */
static AZ_NOINLINE void az_finish_start_warning(uint8_t mask, float start_c, float t_test_c, float max_ramp, float total_s, char *err_msg,
                                                size_t err_cap)
{
    if (!err_msg || err_cap == 0u) return;
    az_model_warn_t mw;
    memset(&mw, 0, sizeof(mw));
    size_t n = 0u;
    err_msg[0] = '\0';
    if (az_check_feasibility(mask, start_c, t_test_c, max_ramp, &mw)) n = az_write_model_warning(err_msg, err_cap, &mw);
    if (n > 0u && n + 2u < err_cap) {
        err_msg[n] = ' ';
        if (!autotune_az_start_warning(total_s, err_msg + n + 1u, err_cap - n - 1u)) err_msg[n] = '\0';
    } else if (n == 0u) {
        (void)autotune_az_start_warning(total_s, err_msg, err_cap);
    }
    az_append_first_heat_note(err_msg, err_cap);
    az_append_window_note(mask, err_msg, err_cap);
}

static AZ_NOINLINE bool az_check_idle(char *err_msg, size_t err_cap)
{
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    bool running = state_is_running(s_at.state);
    uint8_t zone = s_at.zone_index;
    bool reserved = s_at.external_write_reserved;
    xSemaphoreGive(s_at.lock);
    if (running) {
        if (err_msg) snprintf(err_msg, err_cap, "autotune already running on zone %u", (unsigned)zone + 1u);
        return false;
    }
    if (reserved) {
        if (err_msg) snprintf(err_msg, err_cap, "a gain write is in progress");
        return false;
    }
    return true;
}

/* ---- E3k: the run (claim, executor start, tick, single exit funnel) ----------------------------------------------- */

/* The one locked ownership helper behind autotune_engine_is_active_on_zone() (handed_over_only: from the relay hand-over on,
 * E3o; plan section 3 "from hand-over on", profile_executor_run.c refuses starts on active zones) and
 * autotune_engine_reserve_zone_for_external_write() (every tuned zone for the whole run: zone writes return 409). */
bool autotune_az_zone_claimed_locked(uint8_t zone_index, bool handed_over_only)
{
    if (s_at.state != AUTOTUNE_ENGINE_ALLZONES || s_at.scope != AUTOTUNE_SCOPE_ALL) return false;
    if (zone_index >= 8u || !(s_at.az_tuned_mask & (1u << zone_index))) return false;
    return !handed_over_only || s_at.az_phase == AUTOTUNE_AZ_RELAY;
}

bool autotune_engine_get_az_result(uint8_t zone, az_result_t *out)
{
    if (!out || zone >= 3u) return false;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    *out = s_at.az_res[zone];
    xSemaphoreGive(s_at.lock);
    return true;
}

bool autotune_engine_allzones_active(void)
{
    if (s_at.lock == NULL) return false;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    bool on = (s_at.state == AUTOTUNE_ENGINE_ALLZONES && s_at.scope == AUTOTUNE_SCOPE_ALL);
    xSemaphoreGive(s_at.lock);
    return on;
}

bool autotune_engine_allzones_active_unlocked(void)
{
    return s_at.lock != NULL && s_at.state == AUTOTUNE_ENGINE_ALLZONES && s_at.scope == AUTOTUNE_SCOPE_ALL;
}

/* ATWIN L2: the LCD says why an all-zones autotune ended on its own. True (and the reason copied, NUL-terminated) while the last all-zones run ended ABORTED
 * for a reason that was not the operator's own Stop; stays until the next run starts. Lock-free like the other _unlocked reads (a UI refresh; a torn copy shows one wrong line for one second). */
bool autotune_engine_allzones_ended_reason_unlocked(char *out, size_t cap)
{
    if (out == NULL || cap == 0u) return false;
    out[0] = '\0';
    if (s_at.lock == NULL || s_at.scope != AUTOTUNE_SCOPE_ALL || s_at.az_end_op) return false;
    if (s_at.state == AUTOTUNE_ENGINE_DONE) { /* finished, but nothing the operator can save (the same test as the persisted record's): say so, the page and the LCD must not stay silent */
        bool any = false;
        for (uint8_t z = 0; z < 3u; z++) {
            if ((s_at.az_tuned_mask & (1u << z)) && (s_at.az_res[z].kind == AUTOTUNE_AZ_RES_FULL || s_at.az_res[z].kind == AUTOTUNE_AZ_RES_QUICK ||
                (s_at.az_res[z].kind == AUTOTUNE_AZ_RES_SKIPPED && autotune_az_flags_save_on_request(s_at.az_flags)))) any = true;
        }
        if (s_at.az_tuned_mask != 0u && (!autotune_az_flags_accept_ok(s_at.az_flags) || !any)) snprintf(out, cap, "no result that can be saved");
        return out[0] != '\0';
    }
    if (s_at.state != AUTOTUNE_ENGINE_ABORTED) return false;
    snprintf(out, cap, "%s", s_at.abort_reason);
    return out[0] != '\0';
}

/* begin_run's clears, for the all-zones start: the operator starting a new run acknowledges an earlier autotune guard trip
 * (caller holds s_at.lock, exactly as begin_run does). */
static AZ_NOINLINE void az_clear_stale_trips_locked(uint8_t mask)
{
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        if ((mask & (1u << z)) && relay_authority_zone_latched_blocked(z)) relay_authority_set_zone_blocked(z, false);
    }
    if (s_at.global_fault_source != 0 && s_at.safety) {
        (void)safety_link_set_fault_source(s_at.safety, s_at.global_fault_source, false);
    }
    s_at.global_fault_source = 0;
}

/* Claims the engine for the run (state ALLZONES) under one lock hold: a second start, a single-zone start and an external
 * writer all see it from this point. False with a reason when something else got in first. */

static AZ_NOINLINE bool az_claim(az_ws_t *w, uint8_t mask, float est_s, uint32_t zones_gen, char *err_msg, size_t err_cap)
{
    uint32_t sig[3];
    for (uint8_t z = 0; z < 3u; z++) sig[z] = (mask & (1u << z)) ? autotune_az_zone_sig(z) : 0u; /* the zones module takes its own lock inside these getters; ours is taken after */
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    if (state_is_running(s_at.state) || s_at.external_write_reserved) {
        xSemaphoreGive(s_at.lock);
        if (err_msg) snprintf(err_msg, err_cap, "autotune already running or a gain write is in progress");
        return false;
    }
    /* E6b: the claim leaves the previous result (flags, K_i table, per-zone results, trace) alone: a refused executor start releases it again
     * (az_unclaim restores the saved fields) and a DONE unaccepted result must survive that. az_commit_start clears them once the executor accepted. */
    if (zones_config_changed_since(zones_gen)) { /* E6b: the zones were edited since this start began: its checks described another config */
        xSemaphoreGive(s_at.lock);
        if (err_msg) snprintf(err_msg, err_cap, "the zones configuration changed while the run was starting: nothing was started, try again");
        return false;
    }
    s_at.az_prev.state = s_at.state;
    s_at.az_prev.end_op = s_at.az_end_op;
    memcpy(s_at.az_prev.abort_reason, s_at.abort_reason, sizeof(s_at.az_prev.abort_reason));
    s_at.az_prev.method = s_at.method;
    s_at.az_prev.scope = s_at.scope;
    s_at.az_prev.phase = s_at.az_phase;
    s_at.az_prev.mask = s_at.az_tuned_mask;
    memcpy(s_at.az_prev.sig, s_at.az_sig, sizeof(s_at.az_prev.sig));
    s_at.az_prev.zone_index = s_at.zone_index;
    s_at.az_prev.tau_climb_s = s_at.tau_climb_s;
    s_at.az_prev.est_remaining_s = s_at.est_remaining_s;
    s_at.method = AUTOTUNE_METHOD_ALLZONES;
    s_at.scope = AUTOTUNE_SCOPE_ALL;
    s_at.az_phase = AUTOTUNE_AZ_BRINGUP;
    s_at.az_tuned_mask = mask;
    memcpy(s_at.az_sig, sig, sizeof(sig));
    s_at.zone_index = w->zi[0];
    s_at.tau_climb_s = 0.0f;
    s_at.est_remaining_s = est_s;
    s_at.az_started = false;
    s_at.az_abort_req = false;
    s_at.az_abort_op = false;
    s_at.az_end_op = false;
    s_at.az_ws = w;
    s_at.state = AUTOTUNE_ENGINE_ALLZONES;
    xSemaphoreGive(s_at.lock);
    return true;
}

/* After the executor accepted the start (never before: a refused start must leave an earlier result and a guard latch
 * untouched): clear the stale trips of the tuned zones and the previous run's result. */
static AZ_NOINLINE void az_commit_start(uint8_t mask, float stated_c, bool defaulted)
{
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    az_clear_stale_trips_locked(mask);
    s_at.az_run_gen++; /* E6b: a download of the previous run's trace sees this and stops */
    s_at.az_restored = false;
    s_at.az_saved_at_s = 0u;
    s_at.az_flags = 0u; /* E6b: the previous run's result goes only now, with the start accepted */
    for (int i = 0; i < 3; i++) s_at.az_u_cp[i] = NAN;
    s_at.az_cp_s = 0u;
    s_at.az_t_test_c = NAN;
    s_at.az_t_stated_c = stated_c;
    s_at.az_t_defaulted = defaulted;
    s_at.az_long_warmup = s_az_long_warmup;
    s_at.az_t_amb_c = s_at.az_t_cp_c = NAN;
    for (int i = 0; i < 3; i++) s_at.az_k_i[i] = s_at.az_w_i[i] = s_at.az_kprime_dwell[i] = s_at.az_l_meas_s[i] = NAN;
    s_at.az_dwell_s = 0u;
    s_at.az_dwell_max_left_s = s_at.az_relay_need_s = 0u;
    s_at.az_warmup_hold = false;
    for (uint8_t z = 0; z < 3u; z++) memset(&s_at.az_res[z], 0, sizeof(s_at.az_res[z])); /* kind NONE */
    s_at.elapsed_s = 0u;
    s_at.trace_count = 0u;
    s_at.az_trace_period_s = (uint16_t)(AZ_TRACE_STRIDE * AAZ_GB_SAMPLE_S);
    memset(s_at.az_trace_duty, 0, sizeof(s_at.az_trace_duty));
    memset(s_at.az_trace_seg, 0, sizeof(s_at.az_trace_seg));
    memset(s_at.az_trace_flag, 0, sizeof(s_at.az_trace_flag));
    s_at.actual_valid = false;
    s_at.duty = 0.0f;
    s_at.model = (fopdt_model_t){0}; /* nothing the previous run left may ever be accepted as this run's result */
    s_at.relay = (relay_model_t){0};
    s_at.proposed_gains = (autotune_gains_t){0};
    s_at.predicted_max_ramp_c_per_hr = 0.0f;
    s_at.target_mode = false;
    s_at.probe_phase = false;
    if (!s_at.az_abort_req) s_at.abort_reason[0] = '\0'; /* E6b: an abort that landed in the claim window keeps its reason */
    s_at.az_started = true;
    xSemaphoreGive(s_at.lock);
    az_persist_erase(); /* the previous run's persisted result goes with its RAM copy; no lock held */
}

static AZ_NOINLINE void az_unclaim(void)
{
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.az_ws = NULL;
    s_at.az_started = false;
    s_at.az_abort_req = false;
    s_at.az_abort_op = false;
    /* E6b: back to what the claim found (IDLE or a DONE unaccepted result), not blanket IDLE */
    s_at.az_tuned_mask = s_at.az_prev.mask;
    memcpy(s_at.az_sig, s_at.az_prev.sig, sizeof(s_at.az_sig));
    s_at.az_phase = s_at.az_prev.phase;
    s_at.scope = s_at.az_prev.scope;
    s_at.method = s_at.az_prev.method;
    s_at.zone_index = s_at.az_prev.zone_index;
    s_at.tau_climb_s = s_at.az_prev.tau_climb_s;
    s_at.est_remaining_s = s_at.az_prev.est_remaining_s;
    s_at.state = s_at.az_prev.state;
    s_at.az_end_op = s_at.az_prev.end_op; /* ATWIN L2: a refused start leaves the earlier end as it was (an operator Stop stays the operator's) */
    memcpy(s_at.abort_reason, s_at.az_prev.abort_reason, sizeof(s_at.abort_reason));
    xSemaphoreGive(s_at.lock);
}

/* After the refusals: allocate the PSRAM workspace (Q10: a failed allocation is a refusal), build the schedule, claim the
 * engine, start the executor run OUTSIDE the lock (s_exec before s_at), and mark the run started. */
static AZ_NOINLINE bool az_launch(uint8_t mask, float start_c, float amb_c, float t_test_c, float max_ramp, float kiln_max_c, bool t_test_defaulted, uint32_t zones_gen,
                                  char *err_msg, size_t err_cap)
{
    tc_hold_bank_reset(); /* tcdrop M3: the start read (az_check_readings) was live; the run starts with a full hold allowance */
    az_ws_t *w = (az_ws_t *)heap_caps_malloc(sizeof(*w), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!w) {
        if (err_msg) snprintf(err_msg, err_cap, "not enough memory for the all-zones workspace (%u kB)", (unsigned)(sizeof(*w) / 1024u));
        return false;
    }
    uint8_t zi[AAZ_MAX_ZONES];
    uint8_t nz = 0;
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT && nz < AAZ_MAX_ZONES; z++) {
        if (mask & (1u << z)) zi[nz++] = z;
    }
    az_sched_t s;
    az_sched(&s, start_c, t_test_c, max_ramp);
    az_ws_init(w, nz, zi, amb_c, start_c, s.t_cp, t_test_c, s.rate, s.candle_rate, max_ramp);
    w->start_hot_c = s_az_start_hot_c >= start_c ? s_az_start_hot_c : start_c; /* E3v */
    if (!az_ws_build(w, mask, err_msg, err_cap)) {
        free(w);
        return false;
    }
    s_az_first_heat_rate_cpm = az_first_heat_rate_cpm();
    w->cfg.first_heat_rate_cpm = s_az_first_heat_rate_cpm;
    w->kiln_max_c = kiln_max_c;
    w->t_test_defaulted = t_test_defaulted;
    w->start_tick = xTaskGetTickCount();
    const float est_s = autotune_az_estimate_s(start_c, t_test_c, max_ramp, kiln_max_c, s_az_first_heat_rate_cpm); /* ATEST: the displayed time */
    w->long_warmup = s_az_long_warmup;
    w->honest_total_s = est_s; /* display only (az_status_update); a run built any other way keeps 0 and shows the in-run estimate as before */
    if (!az_claim(w, mask, est_s, zones_gen, err_msg, err_cap)) {
        free(w);
        return false;
    }
    /* The executor run is started with no engine lock held. A refusal here (readiness, safety, a zone that cannot follow the
     * schedule) leaves nothing started: release the claim, free the workspace. */
    if (!profile_executor_run_autotune(&w->prof, &w->cfg, err_msg, err_cap)) {
        az_unclaim();
        free(w);
        return false;
    }
    az_commit_start(mask, t_test_c, t_test_defaulted);
    return true;
}

/* ---- persisted DONE result (autotune_az_persist.h) ---------------------------------------------------------------- */

#include <time.h>

static uint32_t az_persist_now_s(void)
{
    const time_t t = time(NULL);
    return t > (time_t)1577836800 ? (uint32_t)t : 0u; /* an unsynced clock reads as near 1970: unknown */
}

/* FNV-1a over the words that make a tuned zone "the same plant and controller" as at DONE: tc type, cal offset, the three gains, the model. */
static AZ_NOINLINE void az_fnv(uint32_t *h, const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    for (size_t i = 0; i < n; i++) *h = (*h ^ b[i]) * 16777619u;
}

uint32_t autotune_az_zone_hash(uint8_t z)
{
    uint32_t h = 2166136261u;
    uint8_t tc = 0xFFu;
    float f[7] = {0};
    if (!zones_config_get_tc_type(z, &tc)) tc = 0xFFu;
    if (!zones_config_get_cal_offset(z, &f[0])) f[0] = 0.0f;
    if (!zones_config_get_pid(z, &f[1], &f[2], &f[3])) f[1] = f[2] = f[3] = 0.0f;
    if (!zones_config_get_model(z, &f[4], &f[5], &f[6])) f[4] = f[5] = f[6] = 0.0f;
    az_fnv(&h, &tc, sizeof(tc));
    az_fnv(&h, f, sizeof(f));
    return h;
}

/* HOTSAVE: the single-zone counterpart of az_sig + az_hash: the zone's wiring signature (relay mask, thermocouple mask, control
 * class) plus its thermocouple type and calibration offset. NOT the gains or the model: a single-zone result is the new gains
 * and model, so only a change of the plant it describes (rewire, another thermocouple, another type or offset, a disabled zone)
 * makes it wrong for the zone now. Taken at the run's start, compared at Accept. */
uint32_t autotune_sz_zone_sig(uint8_t z)
{
    uint32_t h = autotune_az_zone_sig(z);
    uint8_t tc = 0xFFu;
    float off = 0.0f;
    if (!zones_config_get_tc_type(z, &tc)) tc = 0xFFu;
    if (!zones_config_get_cal_offset(z, &off)) off = 0.0f;
    uint32_t f = 2166136261u;
    az_fnv(&f, &tc, sizeof(tc));
    az_fnv(&f, &off, sizeof(off));
    const uint8_t enabled = (z < zones_config_get_thermo_count()) ? 1u : 0u; /* a disabled zone's stored settings stay: only this tells it was removed */
    az_fnv(&f, &enabled, sizeof(enabled));
    return h ^ (f & 0x7FFFFFFFu); /* bit 31 stays set (autotune_az_zone_sig): a recorded signature is never 0 */
}

/* True when every tuned zone still hashes as it did at DONE. The active kiln_cfg id is not compared (M1): save-as-new changes the id without changing zones. */
bool az_cfg_matches(uint8_t tuned_mask, const uint32_t zhash[3])
{
    for (uint8_t z = 0; z < 3u; z++) {
        if ((tuned_mask & (1u << z)) && autotune_az_zone_hash(z) != zhash[z]) return false;
    }
    return true;
}

/* Called once from az_finish after a DONE exit, outside every lock. The record is built under s_at.lock into a PSRAM block and written after the
 * lock is given; the engine state stays DONE meanwhile. Nothing is stored for a result Accept would refuse (a blocking run flag) or that has no
 * zone to write (B-L4); any older record is erased then. The write carries the store's erase generation: an erase / kiln reset that comes
 * after this record was built drops the write inside the flash worker (B-L1, B-L5); a state change before the write is re-checked after it. */
AZ_NOINLINE void az_persist_save_done(void)
{
    az_persist_rec_t *r = (az_persist_rec_t *)persist_scratch_alloc(sizeof(*r));
    if (r == NULL) {
        ESP_LOGW(AT_TAG, "all-zones result not persisted: no memory");
        return;
    }
    memset(r, 0, sizeof(*r));
    bool ok = false, refused = false;
    const uint32_t gen = autotune_az_persist_gen();
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    if (s_at.state == AUTOTUNE_ENGINE_DONE && s_at.scope == AUTOTUNE_SCOPE_ALL && s_at.az_tuned_mask != 0u) {
        bool any = false;
        for (uint8_t z = 0; z < 3u; z++) {
            if ((s_at.az_tuned_mask & (1u << z)) && (s_at.az_res[z].kind == AUTOTUNE_AZ_RES_FULL || s_at.az_res[z].kind == AUTOTUNE_AZ_RES_QUICK ||
                (s_at.az_res[z].kind == AUTOTUNE_AZ_RES_SKIPPED && autotune_az_flags_save_on_request(s_at.az_flags)))) any = true;
        }
        if (!autotune_az_flags_accept_ok(s_at.az_flags) || !any) {
            refused = true;
        } else {
            ok = true;
            s_at.az_restored = false;
            s_at.az_saved_at_s = az_persist_now_s();
            r->saved_at_s = s_at.az_saved_at_s;
            r->tuned_mask = s_at.az_tuned_mask;
            r->cfg_id = s_at.az_cfg_id;
            memcpy(r->zhash, s_at.az_hash, sizeof(r->zhash));
            memcpy(r->sig, s_at.az_sig, sizeof(r->sig));
            r->flags = s_at.az_flags;
            r->dwell_s = s_at.az_dwell_s;
            r->cp_s = s_at.az_cp_s;
            r->t_test_c = s_at.az_t_test_c;
            r->t_amb_c = s_at.az_t_amb_c;
            r->t_cp_c = s_at.az_t_cp_c;
            memcpy(r->k_i, s_at.az_k_i, sizeof(r->k_i));
            memcpy(r->w_i, s_at.az_w_i, sizeof(r->w_i));
            memcpy(r->kprime_dwell, s_at.az_kprime_dwell, sizeof(r->kprime_dwell));
            memcpy(r->l_meas_s, s_at.az_l_meas_s, sizeof(r->l_meas_s));
            memcpy(r->u_cp, s_at.az_u_cp, sizeof(r->u_cp));
            memcpy(r->res, s_at.az_res, sizeof(r->res));
        }
    }
    xSemaphoreGive(s_at.lock);
    if (refused) az_persist_erase();
    if (ok) {
        az_persist_seal(r);
        if (!autotune_az_persist_write(r, gen)) ESP_LOGW(AT_TAG, "all-zones result not persisted: the write failed (RAM only until restart)");
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        const bool still = s_at.state == AUTOTUNE_ENGINE_DONE && s_at.scope == AUTOTUNE_SCOPE_ALL;
        xSemaphoreGive(s_at.lock);
        if (!still) az_persist_erase(); /* B-L1: dismissed / replaced while the write ran: the file must not outlive the RAM result */
    }
    free(r);
}

/* kiln_cfg_swap_is_pending() costs ~1.9 kB of scratch and an NVS read while a swap journal is open: ask at most every 5 s (L4). */
static bool az_swap_pending_throttled(void)
{
    const TickType_t now = xTaskGetTickCount();
    if (s_at.az_swap_cached && (int32_t)(now - s_at.az_swap_next_tick) < 0) return true; /* it was pending a moment ago: not asked again yet */
    const bool pending = kiln_cfg_swap_is_pending();
    s_at.az_swap_cached = pending;
    s_at.az_swap_next_tick = now + pdMS_TO_TICKS(5000);
    return pending;
}

/* Boot restore, ONE attempt, run from the engine task's tick (never from autotune_engine_start: the zones config is not loaded then, and
 * kiln_cfg_store_init re-imports the active package later). It waits for ALL of: autotune_engine_boot_config_ready() (kiln_cfg_store_init has
 * returned), a valid zones config with a thermocouple count, and no kiln-config swap pending. Nothing is erased before then. The record is
 * restored only when it is intact (size, magic, version, layout fingerprint, CRC) and still describes this kiln (tuned set,
 * every tuned zone's signature and hash); a record that fails any of those can never become acceptable and is erased. Accept re-checks all of it. */
AZ_NOINLINE void az_persist_restore_tick(void)
{
    if (s_at.lock == NULL) return;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    const bool pending = s_at.az_boot_ready && !s_at.az_restore_done;
    xSemaphoreGive(s_at.lock);
    if (!pending) return;
    if (!zones_config_is_valid() || zones_config_get_thermo_count() == 0u || az_swap_pending_throttled()) return; /* not settled yet: keep the record, try later */
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.az_restore_done = true;
    xSemaphoreGive(s_at.lock);
    az_persist_rec_t *r = (az_persist_rec_t *)persist_scratch_alloc(sizeof(*r));
    if (r == NULL) return;
    bool erase = false;
    const azp_read_t rd = autotune_az_persist_read(r);
    if (rd == AZP_READ_RETRY) {
        ESP_LOGW(AT_TAG, "persisted all-zones result not read (no memory or I/O error): kept, not restored this boot");
    } else if (rd == AZP_READ_BAD) {
        erase = true;
        ESP_LOGW(AT_TAG, "persisted all-zones result dropped: unreadable or another size");
    } else if (rd == AZP_READ_OK && !az_persist_valid(r, sizeof(*r))) {
        erase = true;
        ESP_LOGW(AT_TAG, "persisted all-zones result dropped: another version or layout, or damaged");
    } else if (rd == AZP_READ_OK) {
        autotune_az_set_t live;
        autotune_az_tuned_set(&live);
        bool match = live.tuned_mask == r->tuned_mask && az_cfg_matches(r->tuned_mask, r->zhash);
        for (uint8_t z = 0; z < 3u && match; z++) {
            if ((r->tuned_mask & (1u << z)) && autotune_az_zone_sig(z) != r->sig[z]) match = false;
        }
        if (!match) {
            erase = true;
            ESP_LOGW(AT_TAG, "persisted all-zones result dropped: the kiln config or the zones changed since the run");
        } else {
            uint8_t first = 0;
            while (!(r->tuned_mask & (1u << first))) first++;
            xSemaphoreTake(s_at.lock, portMAX_DELAY);
            if (s_at.state == AUTOTUNE_ENGINE_IDLE) {
                s_at.method = AUTOTUNE_METHOD_ALLZONES;
                s_at.scope = AUTOTUNE_SCOPE_ALL;
                s_at.az_phase = AUTOTUNE_AZ_NONE;
                s_at.az_tuned_mask = r->tuned_mask;
                s_at.az_cfg_id = r->cfg_id;
                memcpy(s_at.az_hash, r->zhash, sizeof(s_at.az_hash));
                memcpy(s_at.az_sig, r->sig, sizeof(s_at.az_sig));
                s_at.az_flags = r->flags;
                s_at.az_dwell_s = r->dwell_s;
                s_at.az_cp_s = r->cp_s;
                s_at.az_t_test_c = r->t_test_c;
                s_at.az_t_stated_c = NAN; /* atpage: the persisted layout carries no stated value */
                s_at.az_t_defaulted = false;
                s_at.az_long_warmup = false;
                s_at.az_t_amb_c = r->t_amb_c;
                s_at.az_t_cp_c = r->t_cp_c;
                memcpy(s_at.az_k_i, r->k_i, sizeof(r->k_i));
                memcpy(s_at.az_w_i, r->w_i, sizeof(r->w_i));
                memcpy(s_at.az_kprime_dwell, r->kprime_dwell, sizeof(r->kprime_dwell));
                memcpy(s_at.az_l_meas_s, r->l_meas_s, sizeof(r->l_meas_s));
                memcpy(s_at.az_u_cp, r->u_cp, sizeof(r->u_cp));
                memcpy(s_at.az_res, r->res, sizeof(r->res));
                s_at.zone_index = first;
                s_at.az_restored = true;
                s_at.az_saved_at_s = r->saved_at_s;
                s_at.state = AUTOTUNE_ENGINE_DONE;
                ESP_LOGI(AT_TAG, "restored the all-zones autotune result from before the restart (saved at %lu)", (unsigned long)r->saved_at_s);
            }
            xSemaphoreGive(s_at.lock);
        }
    }
    free(r);
    if (erase) (void)autotune_az_persist_erase();
}

/* Accept succeeded, the operator dismissed the result, or a new run starts: the stored copy goes. */
AZ_NOINLINE void az_persist_erase(void)
{
    if (!autotune_az_persist_erase()) ESP_LOGW(AT_TAG, "persisted all-zones result could not be erased");
}

/* B-L2: a single-zone start replaced the stored result under s_at.lock; the start path erases the file right after giving the lock (the tick
 * is the backstop). */
AZ_NOINLINE void az_erase_flush(void)
{
    bool do_it = false;
    if (s_at.lock == NULL) return;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    do_it = s_at.az_erase_pending;
    s_at.az_erase_pending = false;
    xSemaphoreGive(s_at.lock);
    if (do_it) az_persist_erase();
}

/* Operator dismiss, and a kiln-config swap / backup import (the old result describes another kiln): the RAM result goes IDLE and the file is
 * erased (also when the boot restore has not run yet: it must not bring the record back). Returns whether a RAM result was dismissed. */
bool autotune_engine_az_dismiss(void)
{
    if (s_at.lock == NULL) return false;
    bool did = false, erase = false;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    if ((s_at.state == AUTOTUNE_ENGINE_DONE || s_at.state == AUTOTUNE_ENGINE_ABORTED) && s_at.scope == AUTOTUNE_SCOPE_ALL && !s_at.external_write_reserved) {
        s_at.state = AUTOTUNE_ENGINE_IDLE;
        s_at.az_restored = false;
        did = true;
    }
    erase = did || s_at.state == AUTOTUNE_ENGINE_IDLE;
    if (erase) s_at.az_restore_done = true;
    xSemaphoreGive(s_at.lock);
    if (erase) az_persist_erase();
    return did;
}

/* atcard H1 / L5: the operator dismiss behind POST /api/autotune/abort dismiss=1. Under one lock hold it checks what a stale page could lose:
 * nr (a page that saw NO result) is refused while the held all-zones result has a full, quick or skipped tuned zone; and while the engine is idle
 * with the stored result not restored yet (boot), neither form erases anything, because the stored file may hold a saveable result. */
az_dismiss_op_t autotune_engine_az_dismiss_op(bool nr)
{
    if (s_at.lock == NULL) return AZ_DISMISS_NOT_READY;
    az_dismiss_op_t out = AZ_DISMISS_OK;
    bool erase = false;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    const bool held = (s_at.state == AUTOTUNE_ENGINE_DONE || s_at.state == AUTOTUNE_ENGINE_ABORTED) && s_at.scope == AUTOTUNE_SCOPE_ALL;
    bool any = false;
    if (held) {
        for (uint8_t z = 0; z < 3u; z++) {
            if ((s_at.az_tuned_mask & (1u << z)) && (s_at.az_res[z].kind == AUTOTUNE_AZ_RES_FULL || s_at.az_res[z].kind == AUTOTUNE_AZ_RES_QUICK ||
                                                      s_at.az_res[z].kind == AUTOTUNE_AZ_RES_SKIPPED)) any = true;
        }
    }
    if (s_at.state == AUTOTUNE_ENGINE_IDLE && !s_at.az_restore_done) {
        out = AZ_DISMISS_NOT_READY;
    } else if (nr && any) {
        out = AZ_DISMISS_HAS_RESULT;
    } else if (held && !s_at.external_write_reserved) {
        s_at.state = AUTOTUNE_ENGINE_IDLE;
        s_at.az_restored = false;
        erase = true;
    } else if (s_at.state == AUTOTUNE_ENGINE_IDLE) {
        erase = true;
    }
    xSemaphoreGive(s_at.lock);
    if (erase) az_persist_erase();
    return out;
}

/* The single exit funnel of an all-zones run (every end of it, normal or abort, goes through here; no other path may leave
 * the executor's board lock set). Stops the executor WITHOUT touching a latched trip: a FAULTED executor stays FAULTED (its
 * guard latch and fault source are the operator's to acknowledge, halt() would clear them), a PAUSED one is halted, a
 * RUNNING or DONE one gets the hand-over stop (relays off, no fault); then the board lock is cleared and the state set. */
#ifndef AZ_WS_RELEASE
#define AZ_WS_RELEASE(w) free(w) /* host tests override: zero and keep the block so a read after the exit is observable */
#endif
AZ_NOINLINE void az_finish(az_ws_t *w, bool ok_result, const char *reason)
{
    AZ_OUTSIDE_LOCK("run exit");
    if (!w->finishing) { /* the first call fixes the outcome and its text; a retry keeps both */
        w->finishing = true;
        w->finish_ok = ok_result;
        if (reason) {
            xSemaphoreTake(s_at.lock, portMAX_DELAY);
            snprintf(s_at.abort_reason, sizeof(s_at.abort_reason), "%s", reason);
            xSemaphoreGive(s_at.lock);
        }
    }
    profile_exec_at_snapshot_t *sn = &w->snap;
    if (!profile_executor_at_snapshot(sn)) sn->state = (uint8_t)PROFILE_EXEC_IDLE;
    if (sn->state == (uint8_t)PROFILE_EXEC_FAULTED) {
        w->late_fault = true; /* the executor tripped while the run was ending: not a clean or operator exit */
    } else if (sn->state == (uint8_t)PROFILE_EXEC_PAUSED) {
        profile_executor_halt();
    } else if (sn->state == (uint8_t)PROFILE_EXEC_RUNNING || sn->state == (uint8_t)PROFILE_EXEC_DONE) {
        if (!profile_executor_at_stop_for_handover() && sn->state == (uint8_t)PROFILE_EXEC_RUNNING) {
            /* Refused: a run-level fault source is asserted. The executor trips to FAULTED on its next tick, which this
             * funnel then leaves latched; keep the board and retry. After 10 tries the run is HALTED (relays off): the
             * board lock is never cleared, nor the workspace freed, while the executor still runs the schedule. */
            w->late_fault = true;
            if (w->finish_tries < 10u) {
                w->finish_tries++;
                return;
            }
            profile_executor_halt();
        }
    }
    az_relay_release(w); /* E3o: relays off, every hand-over claim released (a no-op before the hand-over) */
    az_result_build(w, w->finish_ok); /* E3p: the per-zone result (refusals included), before the workspace is freed */
    profile_executor_at_board_lock_set(false);
    az_trace_flush(w); /* the partial last sample, before the workspace goes */
    uint32_t zhash[3] = {0u, 0u, 0u};
    int32_t cfg_id = -1;
    if (w->finish_ok) { /* DONE: the kiln config and each tuned zone's tc type / offset / gains / model, read before the lock (the zones lock is not nested in it) */
        cfg_id = kiln_cfg_store_get_active_id();
        for (uint8_t k = 0; k < w->nz; k++) zhash[w->zi[k]] = autotune_az_zone_hash(w->zi[k]);
    }
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.az_cfg_id = cfg_id;
    memcpy(s_at.az_hash, zhash, sizeof(s_at.az_hash));
    s_at.az_flags = w->flags;
    if (w->cp_done) {
        for (uint8_t k = 0; k < w->nz; k++) s_at.az_u_cp[w->zi[k]] = (float)w->u_cp[k];
        s_at.az_cp_s = w->cp_s;
    }
    s_at.tau_climb_s = w->tau_climb_s;
    if (w->ph >= AZ_P_SETTLE || (w->flags & AUTOTUNE_AZ_FLAG_REACH_STOP)) s_at.az_t_test_c = w->t_test_c;
    else s_at.az_t_test_c = NAN; /* atplan: a run that ends before the test was taken shows no level (status_update may have published the planned one) */
    s_at.az_t_amb_c = w->t_amb_c;
    for (uint8_t k = 0; k < w->nz; k++) if (w->l_meas[k] > 0.0f) s_at.az_l_meas_s[w->zi[k]] = w->l_meas[k]; /* E3z */
    s_at.az_t_cp_c = w->cp_done ? w->t_cp_c : NAN;
    if (w->dwell_valid) {
        for (uint8_t k = 0; k < w->nz; k++) {
            s_at.az_k_i[w->zi[k]] = (float)w->dw_k[k]; /* zone-indexed like az_u_cp */
            s_at.az_w_i[w->zi[k]] = (float)w->dw_w[k];
            s_at.az_kprime_dwell[w->zi[k]] = (float)w->dw_kp[k];
        }
        s_at.az_dwell_s = (uint32_t)w->dwell_n * (uint32_t)AAZ_GB_SAMPLE_S;
    }
    for (uint8_t z = 0; z < 3u; z++) s_at.az_res[z].kind = AUTOTUNE_AZ_RES_NONE;
    for (uint8_t k = 0; k < w->nz; k++) s_at.az_res[w->zi[k]] = w->rs[k];
    s_at.est_remaining_s = 0.0f;
    s_at.az_dwell_max_left_s = s_at.az_relay_need_s = 0u;
    s_at.az_warmup_hold = false;
    s_at.az_ws = NULL;
    s_at.az_started = false;
    s_at.az_abort_req = false;
    s_at.az_end_op = w->abort_op || s_at.az_abort_op;
    s_at.az_abort_op = false;
    s_at.state = w->finish_ok ? AUTOTUNE_ENGINE_DONE : AUTOTUNE_ENGINE_ABORTED;
    xSemaphoreGive(s_at.lock);
    const bool persist_done = w->finish_ok;
    AZ_WS_RELEASE(w);
    if (persist_done) az_persist_save_done(); /* once: a DONE exit runs here exactly once; no lock held */
}

AZ_NOINLINE void az_abort_zone(az_ws_t *w, const char *what, uint8_t zone)
{
    snprintf(w->msg, sizeof(w->msg), "zone %u: %s", (unsigned)zone + 1u, what);
    az_finish(w, false, w->msg);
}

/* E3m: a zone is weak or dead (rate test or pinned duty). The text names the zone the guard judged; the neighbour clause is in the message. */
static AZ_NOINLINE void az_abort_weak(az_ws_t *w, uint8_t zone)
{
    snprintf(w->msg, sizeof(w->msg), "zone %u or a neighbour: element weak or dead, or TC out of place", (unsigned)zone + 1u);
    az_finish(w, false, w->msg);
}

/* AT-HEADROOM P4 B6 option 1: a zone pinned in the dwell after a lowering below the stated level (AZG_TEST_STOP) ends the run DONE and flagged, like the settle's out-of-band stop: nothing stored, nothing saveable. */
static AZ_NOINLINE void az_dwell_pinned_stop(az_ws_t *w, uint8_t zone)
{
    w->flags |= AUTOTUNE_AZ_FLAG_TEST_STOP;
    snprintf(w->msg, sizeof(w->msg), "zone %u or a neighbour: element weak or dead, or at its reachable maximum, pinned in the dwell", (unsigned)zone + 1u);
    az_finish(w, true, w->msg);
}

/* E3m: the reachable max. The run ends DONE and flagged at t_c, no dwell result (like test_stop); az_finish copies T_test from SETTLE on. */
static AZ_NOINLINE void az_reach_stop(az_ws_t *w, float t_c, uint8_t zone, const char *fmt)
{
    snprintf(w->msg, sizeof(w->msg), fmt, (unsigned)zone + 1u);
    w->t_test_c = fminf(t_c, w->t_test_c); /* the phase stays what it was: the trace's last sample must not record a SETTLE that never began */
    w->flags |= AUTOTUNE_AZ_FLAG_REACH_STOP;
    az_finish(w, true, w->msg);
}

/* ATEST, display only: the remaining time shown. The honest total of the launched run counts down with the elapsed time, and the in-run estimate takes over when it is larger.
 * honest_total_s 0 (a run with no honest total) shows the in-run estimate exactly. Never negative. Read only by the status and the dashboard. */
float autotune_az_displayed_remaining_s(float in_run_s, float honest_total_s, float elapsed_s)
{
    if (!(honest_total_s > 0.0f)) return in_run_s;
    const float left = fmaxf(0.0f, honest_total_s - elapsed_s);
    return fmaxf(in_run_s, left);
}

static AZ_NOINLINE void az_status_update(az_ws_t *w, const profile_exec_at_snapshot_t *sn)
{
    float mean_c = 0.0f, mean_u = 0.0f;
    for (uint8_t k = 0; k < w->nz; k++) {
        mean_c += w->last_good_c[k];
        mean_u += w->s_c[k];
    }
    mean_c /= (float)w->nz;
    mean_u /= (float)w->nz;
    const bool cand = w->seg_cand != AZ_SEG_NONE && sn->segment_index == w->seg_cand;
    const float est = az_ws_est_remaining_s(w, mean_c, cand && sn->dwelling, cand && !sn->dwelling);
    const uint32_t el = at_ticks_to_s(xTaskGetTickCount() - w->start_tick);
    /* ATEST, display only: the launch showed the honest total, so the first tick must not drop to the in-run estimate. No decision reads this value. */
    const float shown = autotune_az_displayed_remaining_s(est, w->honest_total_s, (float)el);
    uint32_t max_left_s = 0u, need_s = 0u;                  /* ATDWELL-A: the hold's latest end and the testing time, shown in the dwell only */
    if (w->ph == AZ_P_DWELL) {
        const uint32_t dw_left = w->dwell_n < AZ_DWELL_N ? (uint32_t)(AZ_DWELL_N - w->dwell_n) * (uint32_t)AAZ_GB_SAMPLE_S : 0u;
        const uint32_t cap_left = el < (uint32_t)AUTOTUNE_AZ_RUN_CAP_S ? (uint32_t)AUTOTUNE_AZ_RUN_CAP_S - el : 0u;
        max_left_s = dw_left < cap_left ? dw_left : cap_left;
        need_s = az_relay_need_dwell_s(w);
    }
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.az_phase = (w->ph == AZ_P_HOLD) ? AUTOTUNE_AZ_CHECKPOINT : ((w->ph == AZ_P_SETTLE || w->ph == AZ_P_DWELL) ? AUTOTUNE_AZ_DWELL : AUTOTUNE_AZ_BRINGUP);
    if (w->ph >= AZ_P_SETTLE || w->t_plan_c > 0.0f) s_at.az_t_test_c = w->t_test_c; /* atplan: a planned level is shown from the checkpoint on */
    s_at.est_remaining_s = shown;
    s_at.az_dwell_max_left_s = max_left_s;
    s_at.az_warmup_hold = cand && sn->dwelling && !w->long_warmup && !w->cd_ended; /* ATCANDLE-L5: the candle hold the settle rule may still end early */
    s_at.az_relay_need_s = need_s;
    s_at.tau_climb_s = w->tau_climb_s;
    s_at.az_flags = w->flags;
    if (w->cp_done) {
        for (uint8_t k = 0; k < w->nz; k++) s_at.az_u_cp[w->zi[k]] = (float)w->u_cp[k];
        s_at.az_cp_s = w->cp_s;
    }
    s_at.actual_c = mean_c;
    s_at.actual_valid = true;
    s_at.duty = mean_u;
    s_at.elapsed_s = el;
    xSemaphoreGive(s_at.lock);
}

/* The default T_test: max(0.70 x max, min(0.85 x max, 800 C)). A low-maximum kiln keeps the old 0.85 (a 900 C kiln: 765, not 630: at 630 the zones do not settle), 1000 C gives 800, the owner's 1300 C gives 910. */
float autotune_az_default_t_test_c(float kiln_max)
{
    float hi = 0.85f * kiln_max;
    if (hi > AUTOTUNE_AZ_T_TEST_LOW_KILN_C) hi = AUTOTUNE_AZ_T_TEST_LOW_KILN_C;
    const float lo = AUTOTUNE_AZ_T_TEST_DEFAULT_FRACTION * kiln_max;
    return hi > lo ? hi : lo;
}

bool autotune_az_t_test_bounds(float *default_c, float *limit_c)
{
    autotune_az_set_t set;
    autotune_az_tuned_set(&set);
    if (set.tuned_mask == 0u) return false;
    float kiln_max = 0.0f, max_ramp = 0.0f;
    uint8_t zone = 0;
    if (!az_limits(set.tuned_mask, &kiln_max, &zone, &max_ramp, NULL, 0)) return false;
    *default_c = autotune_az_default_t_test_c(kiln_max);
    *limit_c = kiln_max - AUTOTUNE_AZ_T_TEST_KILN_MARGIN_C;
    return true;
}

/* The checkpoint is decided: fit the hold, plan (Q6, aaz_checkpoint_plan), then stop with a flagged result or end the hold. */
static AZ_NOINLINE void az_checkpoint_decide(az_ws_t *w, bool converged)
{
    const uint32_t el = at_ticks_to_s(xTaskGetTickCount() - w->start_tick);
    w->ph = AZ_P_CLIMB;
    const float est = az_ws_est_decision_s(w, w->t_cp_c); /* the stop decision is the origin/dev rule, unchanged by ATTIME (the re-fitted estimate is display only) */
    w->ph = AZ_P_HOLD;
    w->cp_s = el;
    az_ws_checkpoint(w, converged, (double)el + (double)est);
}

/* The detector ended the climb (or the ramp reached the nominal T_test): hold every zone at t_c, then wait for the zones to settle. */
static AZ_NOINLINE void az_climb_detect(az_ws_t *w)
{
    for (uint8_t k = 0; k < w->nz; k++) {
        double m = NAN;
        if (az_ws_climb_gone(w, k, &m)) {
            w->fire_pending = true;
            w->t_fire_c = fminf(w->last_good_c[k], w->t_test_c); /* the FIRED zone's last finite reading (never the mean of the zones), never above the nominal T_test */
            return;
        }
    }
    uint8_t zf = 0u;
    if (az_ws_climb_common(w, &zf)) { /* ATHEADROOM P4: two or more zones, the hungriest one cannot hold the stated level: the test is taken at its reading, accepted like any climb-detector lowering (HR_FIRED) */
        w->fire_pending = true;
        w->t_fire_c = fminf(w->last_good_c[zf], w->t_test_c);
    }
}

static AZ_NOINLINE void az_enter_settle(az_ws_t *w, float t_c, bool fired)
{
    if (w->ph == AZ_P_SETTLE) { /* AT-BUDGETDEAD: an in-place lowering of the level (budget hold during SETTLE, no phase change): the counters gd_fall, gd_pin and gd_pre restart (gd_inph is NOT reset, so the 10 min window still holds samples from before the lowering) and the fall rule goes neighbour-relative until the phase changes */
        memset(w->gd_fall, 0, sizeof(w->gd_fall));
        memset(w->gd_pin, 0, sizeof(w->gd_pin));
        w->gd_pre = 0u;
        w->gd_inplace = 1u;
    } else { /* a lowering from the climb or the single ramp (headroom rule, detector, budget, plan): the phase changes, the guard keeps the flag into SETTLE and clears it when SETTLE ends */
        w->gd_inplace = (isfinite(s_at.az_t_stated_c) && t_c < s_at.az_t_stated_c - 0.5f) ? 1u : 0u;
    }
    w->t_test_c = t_c;
    w->fire_pending = false;
    w->ph = AZ_P_SETTLE;
    w->dw_need_at = 0xFFFFu;
    w->settle_n = 0u;
    w->band_run = 0u;
    w->low_run = 0u;
    w->flags |= fired ? AUTOTUNE_AZ_FLAG_HR_FIRED : AUTOTUNE_AZ_FLAG_CLIMB_DONE;
    az_ws_freeze_kw(w); /* k' at dwell entry is read on the last window of the ramp */
}

/* After the hold-now: wait for every zone to read within the band of T_test (the dwell counts from the start of that stretch). A zone
 * pinned at full command that cannot get there ends the run at T_test (test_stop), flagged; four hours without settling is flagged too. */
static AZ_NOINLINE bool az_settle_sample(az_ws_t *w)
{
    w->settle_n++;
    if (w->fire_pending) return true; /* a hold-now is still to be taken (refused, retried): never start the dwell at the old T_test meanwhile */
    if (az_ws_band_step(w, w->t_test_c)) {
        w->ph = AZ_P_DWELL;
        return true;
    }
    uint8_t pz = 0u;
    if (w->settle_n >= AZ_PIN_SAMPLES && az_ws_pinned_out_of_band(w, w->t_test_c, &pz)) {
        w->flags |= AUTOTUNE_AZ_FLAG_TEST_STOP;
        snprintf(w->msg, sizeof(w->msg), "zone %u or a neighbour: element weak or dead, or at its reachable maximum, out of band, no dwell", (unsigned)pz + 1u);
        az_finish(w, true, w->msg);
        return false;
    }
    if (az_ws_pinned_low_above_band(w, w->t_test_c, &pz)) { /* AT-FIT (c): a zone above the band with its heater off, flat or rising: its neighbours hold it there */
        if (++w->low_run >= AZ_LOW_PIN_SAMPLES) {
            w->flags |= AUTOTUNE_AZ_FLAG_PINNED_LOW;
            snprintf(w->msg, sizeof(w->msg), "zone %u above the band, heater off for 30 min (neighbours heat it): cannot identify, no dwell", (unsigned)pz + 1u);
            az_finish(w, true, w->msg);
            return false;
        }
    } else {
        w->low_run = 0u;
    }
    if (w->settle_n >= AZ_SETTLE_MAX_SAMPLES) {
        w->flags |= AUTOTUNE_AZ_FLAG_DWELL_NONE;
        az_finish(w, true, "the zones did not settle within 4 h of the hold at T_test: no dwell result");
        return false;
    }
    return true;
}

/* The dwell ends: K_i, w_i, the T_test check and k' at dwell entry; the flags say how far the result can be trusted. */
static AZ_NOINLINE void az_dwell_finish(az_ws_t *w, bool soaked, const char *why)
{
    if (!soaked) w->flags |= AUTOTUNE_AZ_FLAG_NOT_SOAKED;
    else az_ws_dwell_take_unconverged(w); /* ATHEADROOM P2: a stationary zone whose hold duty did not converge takes the midpoint of its last-window mean and its fit */
    if (az_ws_dwell_result(w)) w->flags |= AUTOTUNE_AZ_FLAG_DWELL_DONE;
    else w->flags |= AUTOTUNE_AZ_FLAG_DWELL_NONE;
    if (az_relay_begin(w)) return; /* E3o: hand over to the relay; the run ends from az_relay_tick */
    az_finish(w, true, why);
}

static AZ_NOINLINE bool az_dwell_sample(az_ws_t *w)
{
    az_ws_dwell_add(w);
    if (w->dwell_pending == 0u && !w->sc_active && w->dwell_n >= AZ_DWELL_MIN_SAMPLES && w->dwell_n % AZ_DWELL_CHECK_SAMPLES == 0u) {
        w->dwell_pending = (uint8_t)((1u << w->nz) - 1u); /* the stop rule's fits run one zone per tick */
    }
    return true;
}

static AZ_NOINLINE bool az_on_sample(az_ws_t *w, const profile_exec_at_snapshot_t *sn)
{
    const bool in_cp_seg = w->seg_cp != AZ_SEG_NONE && sn->segment_index == w->seg_cp;
    if (w->ph == AZ_P_RAMP && in_cp_seg && sn->dwelling) {
        w->ph = AZ_P_HOLD; /* the T_cp hold has begun: the k' window of ramp 1 is frozen here */
        w->win_frozen = true;
    }
    if (w->seg_cand != AZ_SEG_NONE && sn->segment_index == w->seg_cand && sn->dwelling) w->dwell_ticks += AZ_SAMPLE_TICKS;
    az_ws_sample(w, w->ph == AZ_P_RAMP && in_cp_seg && !sn->dwelling);
    if (!w->long_warmup && !w->cd_ended && w->seg_cand != AZ_SEG_NONE && sn->segment_index == w->seg_cand && sn->dwelling && az_ws_candle_settle(w)) {
        if (profile_executor_at_end_hold()) { /* ATCANDLE1: settled: the hold ends now; a refusal is retried next sample */
            w->cd_ended = true;
            if (w->honest_total_s > 0.0f && (float)w->dwell_ticks < AUTOTUNE_AZ_CANDLE_HOLD_S) w->honest_total_s -= AUTOTUNE_AZ_CANDLE_HOLD_S - (float)w->dwell_ticks; /* the displayed total drops by the hold time not spent */
        }
    }
    w->cd_inv = 0u;
    az_trace_sample(w, sn->segment_index);
    if (w->ph == AZ_P_SETTLE) return az_settle_sample(w);
    if (w->ph == AZ_P_DWELL) return az_dwell_sample(w);
    if (w->n_samples % AZ_REFIT_SAMPLES == 0u) w->refit_pending = (1u << w->nz) - 1u;
    if (w->ph == AZ_P_HOLD) {
        if (!w->cp_done) {
            az_ws_hold_add(w);
            const uint32_t held_s = (uint32_t)w->hold_n * AAZ_GB_SAMPLE_S;
            if (held_s >= AZ_CP_HOLD_MIN_S && w->hold_n % AZ_CP_CHECK_SAMPLES == 0u && w->hc_pending == 0u) az_ws_hold_conv_begin(w); /* fitted one zone per tick */
        }
        return true;
    }
    /* ramp phases: the Q4 duty backoff and the ramp-2 curve cap, through at_set_rate (never during the candle) */
    const bool ramp2 = w->ph == AZ_P_CLIMB && sn->segment_index == w->seg_final && !sn->dwelling;
    const bool ramp_nocp = w->seg_cp == AZ_SEG_NONE && sn->segment_index == w->seg_final && !sn->dwelling;
    if (ramp2 || ramp_nocp || (w->ph == AZ_P_RAMP && in_cp_seg && !sn->dwelling)) {
        const float prev = w->rate_c_per_hr;
        if (az_ws_rate_update(w, ramp2 || ramp_nocp)) { /* the arrival cap also on a run with no checkpoint; the Q4 curve cap stays off there (it needs cp_done) */
            AZ_OUTSIDE_LOCK("set rate");
            if (!profile_executor_at_set_rate(w->rate_c_per_hr)) w->rate_c_per_hr = prev; /* refused: tried again at the next change */
        }
    }
    /* the climb detector: once two 10 min windows of the climb exist, every sample, every tuned zone (plan section 3) */
    /* without a checkpoint the climb is the single ramp to the nominal T_test (RAMP on the final segment): the detector runs there too */
    const bool climbing = w->ph == AZ_P_CLIMB || ramp_nocp;
    if (climbing && !w->fire_pending && ++w->climb_n >= AZ_CLIMB_MIN_SAMPLES) az_climb_detect(w);
    return true;
}

/* atplan: the highest setpoint over the tuned zones (an approach-rate cap on one zone must not hide the others passing the planned level). */
static AZ_NOINLINE float az_max_setpoint_c(const az_ws_t *w, const profile_exec_at_snapshot_t *sn)
{
    float m = sn->zone[w->zi[0]].setpoint_c;
    for (uint8_t k = 1; k < w->nz; k++) if (sn->zone[w->zi[k]].setpoint_c > m) m = sn->zone[w->zi[k]].setpoint_c;
    return m;
}

/* Either the detector fired or the ramp reached the nominal T_test: rewrite the rest of the schedule into one open-ended all-zone hold at
 * that temperature (executor, no lock held). A refusal is retried next tick. */
static AZ_NOINLINE bool az_climb_end_check(az_ws_t *w, const profile_exec_at_snapshot_t *sn)
{
    float t_c;
    bool fired = false;
    if (w->fire_pending) {
        t_c = w->t_fire_c;
        fired = true;
    } else if (w->t_plan_c > 0.0f && w->ph == AZ_P_CLIMB && !sn->dwelling && sn->segment_index == w->seg_final && az_max_setpoint_c(w, sn) >= w->t_plan_c - 0.5f) {
        t_c = w->t_plan_c; /* atplan: the setpoint reached the planned level (the executor's ramp still aims at the stated one): the same arrival as at the nominal T_test */
    } else if ((w->ph == AZ_P_CLIMB || (w->ph == AZ_P_RAMP && w->seg_cp == AZ_SEG_NONE)) && sn->dwelling && sn->segment_index == w->seg_final) {
        t_c = w->t_test_c; /* the ramp arrived at the nominal T_test and the open dwell began */
    } else {
        return false;
    }
    AZ_OUTSIDE_LOCK("hold now");
    if (!profile_executor_at_hold_now(t_c)) {
        if (++w->hold_refused >= AZ_HOLD_REFUSE_MAX) {
            w->flags |= AUTOTUNE_AZ_FLAG_HOLD_REFUSED;
            az_finish(w, false, "the executor refused the hold at T_test 30 times in a row");
            return true; /* the workspace is freed: the caller must not touch it */
        }
        return false;
    }
    w->hold_refused = 0u;
    az_trace_event(w, AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW);
    az_enter_settle(w, t_c, fired && !(w->flags & AUTOTUNE_AZ_FLAG_T_TEST_BUDGET)); /* a budget hold is not the detector firing */
    return false;
}
/* Kept out of az_tick_body so its frame stays small (autotune_engine stack ceiling). */
AZ_NOINLINE void az_abort_blocked(az_ws_t *w, uint32_t src)
{
    if ((src & SAFETY_FAULT_SRC_SAFETY_LINK) != 0u) { /* L3 (LINKSIL review): a firing rides out a silence under 30 s; the test does not */
        snprintf(w->msg, sizeof(w->msg), "the safety processor was silent for 1.5 s or more, so heat was blocked and the test ended (fault sources 0x%02X)", (unsigned)src);
    } else {
        snprintf(w->msg, sizeof(w->msg), "heat is blocked (safety trip, link loss or update), fault sources 0x%02X", (unsigned)src);
    }
    az_finish(w, false, w->msg);
}
/* The dwell stop rule: one zone's fit per tick (Q12), the verdict after the last. True when the run ended. */
static AZ_NOINLINE bool az_dwell_fit_step(az_ws_t *w)
{
    if (w->sc_active && w->cap_fin) az_ws_sc_abort(w); /* the 16 h cap fires in a second chance: today's per-zone state is back, the cap's own fits follow */
    bool via_last = false;
    if (w->sc_active) {
        const TickType_t t0 = xTaskGetTickCount();
        const int r = az_ws_sc_step(w);
        ESP_LOGI(AT_TAG, "all-zones dwell second chance: %u samples, last 60 min fit in %u ms, state %d", (unsigned)w->sc_n, (unsigned)at_ticks_to_ms(xTaskGetTickCount() - t0), r);
        if (r == 0) return false;
        via_last = r > 0;
        if (via_last) {
            ESP_LOGI(AT_TAG, "all-zones dwell accepted on the last 60 min (%u min of dwell)", (unsigned)((unsigned)w->dwell_n * AAZ_GB_SAMPLE_S / 60u));
        }
    } else {
        uint8_t k = 0;
        while (!(w->dwell_pending & (1u << k))) k++;
        w->dwell_pending = (uint8_t)(w->dwell_pending & ~(1u << k));
        const TickType_t t0 = xTaskGetTickCount();
        az_ws_dwell_fit_one(w, k);
        ESP_LOGI(AT_TAG, "all-zones dwell fit slot %u: %u samples in %u ms", (unsigned)k, (unsigned)w->dwell_n, (unsigned)at_ticks_to_ms(xTaskGetTickCount() - t0));
        if (w->dwell_pending != 0u) return false;
        if (!az_ws_dwell_soaked(w) && az_ws_sc_begin(w)) return false; /* ATDWELL-A: today's rule failed after 120 min: the zones are tried on the last 60 min, one per tick */
    }
    {
        const bool soaked = az_ws_dwell_soaked(w);          /* every zone converged: the dwell may stop early */
        const bool accepted = az_ws_dwell_acceptable(w);    /* ATHEADROOM P2: stationary is enough for the run to count as soaked at the end */
        if (w->cap_fin) {
            az_dwell_finish(w, accepted, "whole-run limit of 16 h reached in the dwell: flagged dwell result");
            return true;
        }
        if (soaked || w->dwell_n >= AZ_DWELL_N) {
            az_dwell_finish(w, accepted, via_last ? "dwell measured at T_test on its last 60 min (stationary, u_inf converged): K_i and w_i"
                                                : soaked ? "dwell measured at T_test (stationary, u_inf converged): K_i and w_i"
                                                : accepted ? "dwell ended at the 4 h maximum, stationary but u_inf not converged: midpoint of window mean and fit as hold duty, flagged unconverged"
                                                           : "dwell ended at the 4 h maximum without settling: flagged not soaked");
            return true;
        }
    }
    return false;
}

/* One checkpoint-convergence zone per tick; decides the checkpoint after the last. */
static AZ_NOINLINE void az_hold_conv_tick(az_ws_t *w)
{
    bool conv = false;
    if (!az_ws_hold_conv_step(w, &conv)) return;
    const uint32_t held_s = (uint32_t)w->hold_n * AAZ_GB_SAMPLE_S;
    if (conv || held_s >= AZ_CP_HOLD_MAX_S) az_checkpoint_decide(w, conv);
}

/* One 1 Hz tick of an all-zones run, engine task, no lock held. */
static AZ_NOINLINE void az_tick_body(az_ws_t *w)
{
    if (w->ph == AZ_P_RELAY) { /* E3o: the executor is stopped (or being stopped); the engine drives the zones itself */
        az_relay_tick(w);
        return;
    }
    AZ_OUTSIDE_LOCK("executor snapshot");
    profile_exec_at_snapshot_t *sn = &w->snap;
    if (!profile_executor_at_snapshot(sn) || !sn->valid) {
        /* LOW-3: an abort requested since the tick's own read (an operator Stop that ended the executor's run) is named as that abort, not as an
         * end without the engine; the request is re-read under the lock, as az_relay_tick does. */
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        const bool req = s_at.az_abort_req;
        w->abort_op = req && s_at.az_abort_op;
        xSemaphoreGive(s_at.lock);
        az_finish(w, false, req ? NULL : "the executor run ended without the engine");
        return;
    }
    for (uint8_t k = 0; k < w->nz; k++) if (w->zi[k] < MAX31856_CHANNEL_COUNT) w->tcn_rise[k] = sn->tc_rise_c_s[w->zi[k]];
    w->tcn_mask = (uint8_t)(w->tcn_mask | sn->tc_noise_mask); /* TCNOISE: the executor's latch of this run (result flag only) */
    if (sn->state == (uint8_t)PROFILE_EXEC_FAULTED) {
        /* The executor names the zone whose guard tripped (a global trip marks every zone faulted, so the zone flags cannot say). User numbering is
         * 1-based; the executor's own text may already name the zone, then no prefix. Cut on a word boundary to fit abort_reason, never mid-word. */
        const char *why = sn->fault_reason[0] ? sn->fault_reason : "no reason recorded";
        if (sn->fault_zone >= 0 && strncmp(why, "zone ", 5) != 0) snprintf(w->msg, sizeof(w->msg), "zone %d: %s", (int)sn->fault_zone + 1, why);
        else snprintf(w->msg, sizeof(w->msg), "%s%s", strncmp(why, "zone ", 5) == 0 ? "" : "executor fault: ", why);
        if (strlen(w->msg) >= sizeof(s_at.abort_reason)) {
            size_t cut = sizeof(s_at.abort_reason) - 1;
            while (cut > 0 && w->msg[cut] != ' ') cut--; /* msg[cut] is the first dropped char: a space there means the kept text ends on a whole word */
            if (cut > 0) w->msg[cut] = '\0';
        }
        az_finish(w, false, w->msg); /* the run was stopped, relays off */
        return;
    }
    if (sn->state == (uint8_t)PROFILE_EXEC_PAUSED) {
        az_finish(w, false, "run paused (operator or safety pause): an autotune run cannot be resumed");
        return;
    }
    if (sn->state == (uint8_t)PROFILE_EXEC_DONE) { /* the schedule has an open-ended final hold: DONE means the executor ended without the engine */
        az_finish(w, false, w->ph == AZ_P_CLIMB || w->ph >= AZ_P_SETTLE ? "the executor run ended before the dwell was measured" : "the executor run ended before the checkpoint");
        return;
    }
    if (sn->state != (uint8_t)PROFILE_EXEC_RUNNING) {
        az_finish(w, false, "the executor run stopped");
        return;
    }
    if (at_ticks_to_s(xTaskGetTickCount() - w->start_tick) >= (uint32_t)AUTOTUNE_AZ_RUN_CAP_S) {
        if (w->ph == AZ_P_DWELL && w->dwell_n >= AZ_DWELL_MIN_SAMPLES) { /* the minimum dwell is in: end with what it measured (flagged), the fits one zone per tick */
            if (!w->cap_fin) {
                w->cap_fin = true;
                w->dwell_pending = (uint8_t)((1u << w->nz) - 1u);
            }
            (void)az_dwell_fit_step(w);
            return;
        }
        az_finish(w, false, "whole-run limit of 16 h reached before the dwell: no result");
        return;
    }
    uint32_t src = 0;
    if (relay_authority_on_blocked(s_at.safety, &src)) {
        az_abort_blocked(w, src);
        return;
    }
    for (uint8_t k = 0; k < w->nz; k++) {
        if (sn->zone[w->zi[k]].faulted) {
            az_abort_zone(w, "guard trip", w->zi[k]);
            return;
        }
    }
    const bool sample = az_ws_feed(w, sn);
    for (uint8_t k = 0; k < w->nz; k++) {
        if (w->invalid_ticks[k] >= AZ_SENSOR_INVALID_TICKS) {
            az_abort_zone(w, "thermocouple reading invalid", w->zi[k]);
            return;
        }
    }
    az_ws_note_kprime(w, sn);
    if (w->cfg.aux_enabled) (void)az_ws_note_aux(w, profile_executor_aux_claim_mask()); /* an aux output change restarts the dwell window */
    if (sample && !az_on_sample(w, sn)) return;
    if (sample) {
        uint8_t gz = 0u;
        const az_guard_t g = az_guard_sample(w, sn, at_ticks_to_s(xTaskGetTickCount() - w->start_tick), &gz);
        if (g == AZG_ABORT) {
            az_abort_weak(w, gz);
            return;
        }
        if (g == AZG_TEST_STOP) {
            az_dwell_pinned_stop(w, gz);
            return;
        }
        if (g == AZG_REACH) {
            az_reach_stop(w, w->reach_c, gz, "zone %u: element weak or dead, or at its reachable maximum (full command, flat below the checkpoint): run ends here");
            return;
        }
        if (g == AZG_REACH_PROJ) {
            az_reach_stop(w, w->reach_c, gz, "zone %u: element weak or dead, or too slow for the 16 h limit: early stop on the projected run time, no dwell");
            return;
        }
    }
    float lo = w->last_good_c[0]; /* the lagging zone limits what every zone can hold */
    for (uint8_t k = 1; k < w->nz; k++) lo = fminf(lo, w->last_good_c[k]);
    if (az_guard_budget_hold(w, at_ticks_to_s(xTaskGetTickCount() - w->start_tick), lo)) { /* E3v: hold at the lagging zone's reading and measure a flagged dwell there */
        w->fire_pending = true;
        w->t_fire_c = lo;
        w->flags |= AUTOTUNE_AZ_FLAG_T_TEST_BUDGET;
    }
    if (az_guard_budget_out(w, at_ticks_to_s(xTaskGetTickCount() - w->start_tick))) {
        az_reach_stop(w, w->ph == AZ_P_SETTLE ? w->t_test_c : lo, 0u, "the 90 min dwell no longer fits the 16 h limit: the run ends at the reachable maximum, no dwell result");
        return;
    }
    if (w->cp_done && w->ph == AZ_P_HOLD) {
        if (w->cp_stop) {
            az_finish(w, true, "checkpoint stop: no headroom measured (or the run estimate is over 16 h); flagged checkpoint result");
            return;
        }
        if (profile_executor_at_end_hold()) w->ph = AZ_P_CLIMB; /* refused (not dwelling this tick): retried next tick */
    }
    if (az_climb_end_check(w, sn)) return;
    if ((w->dwell_pending || w->sc_active) && az_dwell_fit_step(w)) return;
    if (w->hc_pending != 0u && !w->cp_done) az_hold_conv_tick(w);
    if (w->refit_pending && w->ph < AZ_P_SETTLE) { /* Q12: one zone per tick, after the sample, outside the lock */
        uint8_t k = 0;
        while (!(w->refit_pending & (1u << k))) k++;
        w->refit_pending &= ~(1u << k);
        const TickType_t t0 = xTaskGetTickCount();
        const bool ok = az_ws_refit_one(w, k);
        ESP_LOGI(AT_TAG, "all-zones gb refit slot %u: %s in %u ms", (unsigned)k, ok ? "model" : "no model",
                 (unsigned)at_ticks_to_ms(xTaskGetTickCount() - t0));
    }
    az_status_update(w, sn);
}

bool autotune_az_task_tick(void)
{
    if (s_at.lock == NULL || s_at.state != AUTOTUNE_ENGINE_ALLZONES) return false; /* peek: re-checked under the lock */
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    az_ws_t *w = (s_at.state == AUTOTUNE_ENGINE_ALLZONES) ? s_at.az_ws : NULL;
    const bool started = s_at.az_started;
    const bool abort_req = s_at.az_abort_req;
    const bool abort_op = s_at.az_abort_op;
    xSemaphoreGive(s_at.lock);
    if (!w) return false;
    if (started && w->finishing) { /* a refused stop of the executor is retried every tick */
        az_finish(w, w->finish_ok, NULL);
        return true;
    }
    if (abort_req && started) { /* user abort or watchdog: the reason is already in abort_reason; only an operator Stop keeps the Quick result */
        w->abort_op = abort_op;
        az_finish(w, false, NULL);
        return true;
    }
    if (started) az_tick_body(w);
    return true;
}

/* ---- entry --------------------------------------------------------------------------------------------------- */

bool autotune_engine_run_all(float t_test_c, char *err_msg, size_t err_cap)
{
    return autotune_engine_run_all_opt(t_test_c, false, err_msg, err_cap);
}

bool autotune_engine_run_all_opt(float t_test_c, bool long_warmup, char *err_msg, size_t err_cap)
{
    s_az_long_warmup = long_warmup;
    const uint32_t zones_gen = zones_config_generation(); /* E6b: the claim refuses if the zones moved since the checks below */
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

    float kiln_max = 0.0f, max_ramp = 0.0f, start_c = 0.0f, amb_c = AUTOTUNE_FALLBACK_AMBIENT_C;
    uint8_t kiln_max_zone = first;
    if (!az_limits(set.tuned_mask, &kiln_max, &kiln_max_zone, &max_ramp, err_msg, err_cap)) return false;
    if (isnan(t_test_c)) {
        if (err_msg) snprintf(err_msg, err_cap, "T_test is not a number");
        return false;
    }
    const bool t_test_defaulted = t_test_c == 0.0f;
    if (t_test_defaulted) t_test_c = autotune_az_default_t_test_c(kiln_max); /* only exactly 0 means default */
    if (!(t_test_c > 0.0f)) {
        if (err_msg) snprintf(err_msg, err_cap, "T_test must be positive (0 selects the default)");
        return false;
    }
    if (!az_check_t_test(t_test_c, kiln_max, kiln_max_zone, t_test_defaulted, err_msg, err_cap)) return false;
    if (!az_check_readings(set.tuned_mask, t_test_c, &start_c, &amb_c, err_msg, err_cap)) return false;

    max_ramp = az_clamp_ramp_to_s8(max_ramp);
    const float est_s = autotune_az_estimate_best_case_s(start_c, t_test_c, max_ramp); /* the refusal stays on the best case (ATEST) */
    if (autotune_az_start_refused(est_s)) {
        if (err_msg) {
            snprintf(err_msg, err_cap,
                     "expected run time %.1f h is over the %.0f h limit: lower T_test or the dwell, or skip the relay",
                     (double)(est_s / 3600.0f), (double)(AUTOTUNE_AZ_RUN_CAP_S / 3600.0f));
        }
        return false;
    }

    const float fit_s = autotune_az_estimate_s(start_c, t_test_c, max_ramp, kiln_max, az_first_heat_rate_cpm()); /* ATEST: the warning and the displayed time use the honest estimate */
    const float total_s = autotune_az_predicted_total_s(fit_s, az_relay_need_start_s(set.tuned_mask));
    if (!az_launch(set.tuned_mask, start_c, amb_c, t_test_c, max_ramp, kiln_max, t_test_defaulted, zones_gen, err_msg, err_cap)) return false;
    az_finish_start_warning(set.tuned_mask, start_c, t_test_c, max_ramp, total_s, err_msg, err_cap);
    return true;
}
#endif /* AZ_TUNED_SET_ONLY */
