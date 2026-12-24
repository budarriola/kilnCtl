#include "run_energy_feed.h"

#include <math.h>
#include <string.h>

#include "autotune_engine.h"
#include "ct_topology.h"
#include "esp_attr.h" /* EXT_RAM_BSS_ATTR: telemetry-task-only data, no ISR/DMA/cache-off access */
#include "hal_time.h"
#include "heat_enable.h"
#include "kiln_io.h"
#include "relay_authority.h"
#include "run_energy.h"
#include "safety_cfg_store.h"
#include "time_sync.h"
#include "zones_config_accessors.h"
#include "zones_config_query.h"

#define FEED_PARAM_MAX_EXPECTED_POWER_W ((uint16_t)0x0319u) /* Pico whole-kiln nameplate power (safety_cfg_store) */
#define FEED_PARAM_CT_INSTALLED ((uint16_t)0x0109u)          /* ct_installed (same read guard 3 uses) */
#define FEED_PARAM_K_CT_BASE ((uint16_t)0x0308u)             /* k_ct_v_per_a of channel 0..2; 0 = channel not commissioned */
#define FEED_NAMEPLATE_REFRESH_S 30u

_Static_assert(MAX31856_CHANNEL_COUNT <= RUN_ENERGY_MAX_ZONES, "run_energy zone arrays must cover every zone");
_Static_assert(RUN_ENERGY_JUMP_MIN_DT_MS == SAFETY_LINK_POWER_FRESH_MS, "the jump bound's dt floor is the Frame E freshness limit");

/* L2: every static here is zero-initialised and lives in PSRAM (the telemetry task is the only user). */
static SafetyLinkClass *s_link;
static const kiln_io_t *s_io;
static EXT_RAM_BSS_ATTR float s_plate_w[MAX31856_CHANNEL_COUNT];
static EXT_RAM_BSS_ATTR uint8_t s_zone_relays[MAX31856_CHANNEL_COUNT]; /* relay mask bits 0..3 per zone (bit N-1 = relay N) */
static EXT_RAM_BSS_ATTR float s_plate_total_w;
static EXT_RAM_BSS_ATTR bool s_cfg_trusted; /* every heater-relay zone has a commissioned current sensor (configuration half of the H2 rule) */
static EXT_RAM_BSS_ATTR bool s_plate_known;  /* the refresh has run since the last idle period */
static EXT_RAM_BSS_ATTR uint32_t s_plate_age_s;

void run_energy_feed_set_link(SafetyLinkClass *link)
{
    s_link = link;
    run_energy_init(); /* boot, before the telemetry task starts: initialises the module's lock */
}

void run_energy_feed_set_io(const kiln_io_t *io)
{
    s_io = io;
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
 * zone_sweep_expected_coil_current_a() uses); when that is unknown too, 0 (run_energy counts 0 and flags it). Also the zones' relay masks and the
 * configuration half of the measured-mode trust rule (H2a):
 *   - ct_installed is set and nonzero, and the CT topology is NOT summed;
 *   - EVERY zone that has a heater relay (relay mask nonzero) maps at least one current channel (zones_config_get_ct_mask) and every channel it
 *     maps has a commissioned k_ct (> 0).
 * A summed topology (all three zone_ct_channel entries 2: one sensor on the supply) is NOT trusted: the Pico's per-channel power is not
 * defined for it, and if the configuration cannot tell, measured mode is not used. The Pico's own calibrated and mains-voltage-configured bits
 * are the other half (checked every tick in run_energy_feed_service()). */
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
        uint8_t rm = 0u;
        s_zone_relays[z] = (z < n && zones_config_get_relay_mask(z, &rm)) ? (uint8_t)(rm & 0x0Fu) : 0u;
    }
    s_plate_total_w = total;

    bool installed = false, topo_set = false;
    uint8_t topo_map[3] = { 0u, 1u, 2u }, topo_mask = 0u, topo_val = 0u;
    float k_ct[3] = { 0.0f, 0.0f, 0.0f };
    const size_t count = safety_cfg_store_param_count();
    for (size_t i = 0; i < count; i++) {
        safety_cfg_param_t row;
        memset(&row, 0, sizeof(row));
        if (!safety_cfg_store_get_by_index(i, &row) || !row.set) {
            continue;
        }
        if (row.param_id == FEED_PARAM_CT_INSTALLED) {
            installed = row.value.u8_val != 0u;
        } else if (row.param_id >= FEED_PARAM_K_CT_BASE && row.param_id < FEED_PARAM_K_CT_BASE + 3u) {
            k_ct[row.param_id - FEED_PARAM_K_CT_BASE] = row.value.f32_val;
        } else if (row.param_id == CT_TOPOLOGY_PARAM_ID) {
            topo_set = true;
            topo_val = row.value.u8_val;
        } else if (row.param_id >= CT_TOPOLOGY_ZONE_CH_BASE && row.param_id < CT_TOPOLOGY_ZONE_CH_BASE + 3u) {
            topo_map[row.param_id - CT_TOPOLOGY_ZONE_CH_BASE] = row.value.u8_val;
            topo_mask |= (uint8_t)(1u << (row.param_id - CT_TOPOLOGY_ZONE_CH_BASE));
        }
    }
    uint8_t ct_mask[MAX31856_CHANNEL_COUNT];
    memset(ct_mask, 0, sizeof(ct_mask));
    for (uint8_t z = 0; z < n && z < MAX31856_CHANNEL_COUNT; z++) {
        uint8_t cm = 0u;
        ct_mask[z] = zones_config_get_ct_mask(z, &cm) ? cm : 0u;
    }
    s_cfg_trusted = run_energy_sensing_covers_heaters((n < MAX31856_CHANNEL_COUNT) ? n : MAX31856_CHANNEL_COUNT, s_zone_relays, ct_mask, k_ct, installed,
                                                      ct_topology_derive_summed(topo_map, topo_mask, topo_set, topo_val));
}

/* Per zone, the fraction of its heater relay(s) that the output stage has commanded ON right now (the relay shadow: the post minimum-on-time,
 * post load-cap, post-PWM state actually written to the expander, so it covers an executor run and the autotune relay phase alike). Zero for
 * every zone while the safety side blocks relays (E-stop, trip, link loss: relay_authority_on_blocked) or heat is not enabled (K4 request not
 * granted), and for a zone the executor reports heat_blocked. On/off zones count like heater zones (relay mask + nameplate). Aux outputs
 * (spare relays) are in no zone's relay mask and have no nameplate, so they count nothing. */
static void feed_zone_on(const profile_exec_status_t *fst, float *on)
{
    bool blocked[MAX31856_CHANNEL_COUNT];
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        blocked[z] = fst->zones[z].heat_blocked;
    }
    const bool heat_ok = s_io != NULL && !relay_authority_on_blocked(s_link, NULL) && heat_enable_is_granted();
    run_energy_zone_on_fractions(MAX31856_CHANNEL_COUNT, s_zone_relays, (s_io != NULL) ? kiln_io_get_relay_shadow(s_io) : 0u, heat_ok, blocked, on);
}

void run_energy_feed_service(const profile_exec_status_t *fst)
{
    /* M2: one run = an executor run (RUNNING/PAUSED) or an autotune session. The all-zones relay phase runs with the executor IDLE (hand-over) and
     * the engine active; the executor run key is unchanged through the hand-over, so the accounting carries on in the same buckets. */
    const bool run_active = run_energy_run_active(fst->state == PROFILE_EXEC_RUNNING || fst->state == PROFILE_EXEC_PAUSED, autotune_engine_is_active());
    run_energy_in_t in;
    memset(&in, 0, sizeof(in));
    in.run_active = run_active;
    in.now_ms = (uint32_t)(hal_time_now_us() / 1000u);
    in.now_utc = time_sync_utc_or_zero();
    in.pico_power_w = NAN;
    if (s_link != NULL) {
        safety_link_power_energy_t pe;
        if (safety_link_get_power_energy_ex(s_link, &pe) == ESP_OK) {
            in.pico_valid = pe.valid;
            in.pico_wh = pe.energy_wh;
            in.pico_power_w = pe.power_total_w;
            in.measured_trusted = run_energy_measured_trusted(pe.valid, pe.calibrated, pe.mains_configured, s_cfg_trusted);
        }
    }
    float on[MAX31856_CHANNEL_COUNT];
    if (run_active) {
        in.run_key = profile_executor_run_key();
        if (!s_plate_known || s_plate_age_s >= FEED_NAMEPLATE_REFRESH_S) {
            feed_refresh_nameplates();
            s_plate_known = true;
            s_plate_age_s = 0u;
        }
        s_plate_age_s++;
        feed_zone_on(fst, on);
    } else {
        s_plate_known = false; /* re-read at the next run start */
        memset(on, 0, sizeof(on));
    }
    in.zone_count = MAX31856_CHANNEL_COUNT;
    in.zone_on = on;
    in.zone_nameplate_w = s_plate_w;
    in.nameplate_total_w = s_plate_total_w;
    run_energy_tick(&in);
}
