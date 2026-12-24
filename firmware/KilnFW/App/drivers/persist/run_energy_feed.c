#include "run_energy_feed.h"

#include <math.h>
#include <string.h>

#include "hal_time.h"
#include "run_energy.h"
#include "safety_cfg_store.h"
#include "time_sync.h"
#include "zones_config_accessors.h"
#include "zones_config_query.h"

#define FEED_PARAM_MAX_EXPECTED_POWER_W ((uint16_t)0x0319u) /* Pico whole-kiln nameplate power (safety_cfg_store) */
#define FEED_NAMEPLATE_REFRESH_S 30u

_Static_assert(MAX31856_CHANNEL_COUNT <= RUN_ENERGY_MAX_ZONES, "run_energy zone arrays must cover every zone");

static SafetyLinkClass *s_link;
static float s_plate_w[MAX31856_CHANNEL_COUNT];
static float s_plate_total_w;
static uint32_t s_plate_age_s = FEED_NAMEPLATE_REFRESH_S;

void run_energy_feed_set_link(SafetyLinkClass *link)
{
    s_link = link;
}

/* The committed whole-kiln nameplate (0x0319), 0 when unset. Same read the all-zones autotune uses for its first-heat estimate. */
static float feed_kiln_nameplate_w(void)
{
    const size_t count = safety_cfg_store_param_count();
    for (size_t i = 0; i < count; i++) {
        safety_cfg_param_t row;
        memset(&row, 0, sizeof(row));
        if (!safety_cfg_store_get_by_index(i, &row) || row.param_id != FEED_PARAM_MAX_EXPECTED_POWER_W) {
            continue;
        }
        if (row.set && isfinite(row.value.f32_val) && row.value.f32_val > 0.0f) {
            return row.value.f32_val;
        }
        return 0.0f;
    }
    return 0.0f;
}

/* Per-zone watts: the zone's own coil_power_w; when 0, an equal share of the whole-kiln nameplate across the zones (the rule
 * zone_sweep_expected_coil_current_a() uses); when that is unknown too, 0 (run_energy counts 0 and flags it). */
static void feed_refresh_nameplates(void)
{
    const float kiln_w = feed_kiln_nameplate_w();
    const uint8_t n = zones_config_get_thermo_count();
    float total = 0.0f;
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        float w = 0.0f;
        if (z < n && zones_config_get_coil_power_w(z, &w) && isfinite(w) && w > 0.0f) {
            /* explicit override */
        } else if (z < n && n > 0u && kiln_w > 0.0f) {
            w = kiln_w / (float)n;
        } else {
            w = 0.0f;
        }
        s_plate_w[z] = w;
        total += w;
    }
    s_plate_total_w = total;
}

void run_energy_feed_service(const profile_exec_status_t *fst)
{
    const bool run_active = (fst->state == PROFILE_EXEC_RUNNING || fst->state == PROFILE_EXEC_PAUSED);
    run_energy_in_t in;
    memset(&in, 0, sizeof(in));
    in.run_active = run_active;
    in.now_ms = (uint32_t)(hal_time_now_us() / 1000u);
    in.now_utc = time_sync_utc_or_zero();
    in.pico_power_w = NAN;
    if (s_link != NULL) {
        bool valid = false;
        double wh = 0.0;
        float p = NAN;
        if (safety_link_get_power_energy(s_link, &valid, &wh, &p) == ESP_OK) {
            in.pico_valid = valid;
            in.pico_wh = wh;
            in.pico_power_w = p;
        }
    }
    float duty[MAX31856_CHANNEL_COUNT];
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        duty[z] = (run_active && fst->zones[z].active) ? fst->zones[z].duty : 0.0f;
    }
    if (run_active) {
        in.run_key = profile_executor_run_key();
        if (s_plate_age_s >= FEED_NAMEPLATE_REFRESH_S) {
            feed_refresh_nameplates();
            s_plate_age_s = 0u;
        }
        s_plate_age_s++;
    } else {
        s_plate_age_s = FEED_NAMEPLATE_REFRESH_S; /* re-read at the next run start */
    }
    in.zone_count = MAX31856_CHANNEL_COUNT;
    in.zone_duty = duty;
    in.zone_nameplate_w = s_plate_w;
    in.nameplate_total_w = s_plate_total_w;
    run_energy_tick(&in);
}
