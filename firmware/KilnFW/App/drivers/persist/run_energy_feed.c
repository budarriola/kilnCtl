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

_Static_assert(MAX31856_CHANNEL_COUNT <= RUN_ENERGY_MAX_ZONES, "run_energy zone arrays must cover every zone");
_Static_assert(RUN_ENERGY_JUMP_MIN_DT_MS == SAFETY_LINK_POWER_FRESH_MS, "the jump bound's dt floor is the Frame E freshness limit");

/* L2: every static here is zero-initialised and lives in PSRAM (the telemetry task is the only user). */
static SafetyLinkClass *s_link;
static const kiln_io_t *s_io;
static EXT_RAM_BSS_ATTR float s_plate_w[MAX31856_CHANNEL_COUNT];
static EXT_RAM_BSS_ATTR uint8_t s_zone_relays[MAX31856_CHANNEL_COUNT]; /* relay mask bits 0..3 per zone (bit N-1 = relay N) */
static EXT_RAM_BSS_ATTR float s_plate_total_w;
static EXT_RAM_BSS_ATTR uint32_t s_idle_plate_age_s;
static EXT_RAM_BSS_ATTR bool s_idle_plates_known;
static EXT_RAM_BSS_ATTR run_energy_gather_t s_gather; /* refresh schedule and the configuration half of the H2 rule (run_energy_gather) */

void run_energy_feed_set_link(SafetyLinkClass *link)
{
    s_link = link;
    run_energy_init(); /* boot, before the telemetry task starts: initialises the module's lock */
}

void run_energy_feed_set_io(const kiln_io_t *io)
{
    s_io = io;
}

SafetyLinkClass *run_energy_feed_get_link(void)
{
    return s_link;
}

const kiln_io_t *run_energy_feed_get_io(void)
{
    return s_io;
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

/* Per-zone watts: the zone's own coil_power_w; when 0, an on/off zone counts nothing (run_energy_zone_relays)
 * and a heating zone gets an equal share of the whole-kiln nameplate across the heating zones (the rule
 * zone_sweep_expected_coil_current_a() uses); when that is unknown too, 0 (run_energy counts 0 and flags it). Also the zones' relay masks and the
 * configuration half of the measured-mode trust rule (H2a):
 *   - ct_installed is set and nonzero, and the CT topology is NOT summed;
 *   - EVERY zone that has a heater relay (relay mask nonzero) maps at least one current channel (zones_config_get_ct_mask) and every channel it
 *     maps has a commissioned k_ct (> 0).
 * A summed topology (all three zone_ct_channel entries 2: one sensor on the supply) is NOT trusted: the Pico's per-channel power is not
 * defined for it, and if the configuration cannot tell, measured mode is not used. The Pico's own calibrated and mains-voltage-configured bits
 * are the other half (checked every tick in run_energy_feed_service()). */
static bool feed_refresh_nameplates(void)
{
    const float kiln_w = feed_kiln_nameplate_w();
    const uint8_t n = zones_config_get_thermo_count();
    /* The equal share divides by the heating zones only: an on/off zone (vent, fan) without a power of its own counts 0 W. */
    uint8_t heaters = 0u;
    for (uint8_t z = 0; z < n && z < MAX31856_CHANNEL_COUNT; z++) {
        zone_type_t zt = ZONE_TYPE_HEATER;
        if (!zones_config_get_zone_type(z, &zt) || zt != ZONE_TYPE_ON_OFF) {
            heaters++;
        }
    }
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        float own = 0.0f;
        const bool own_known = z < n && zones_config_get_coil_power_w(z, &own);
        zone_type_t ztype = ZONE_TYPE_HEATER;
        const bool onoff = z < n && zones_config_get_zone_type(z, &ztype) && ztype == ZONE_TYPE_ON_OFF;
        const float w = (z < n) ? run_energy_zone_nameplate_w(own, own_known, kiln_w, heaters, onoff) : 0.0f;
        s_plate_w[z] = w;
        uint8_t rm = 0u;
        s_zone_relays[z] = (z < n && zones_config_get_relay_mask(z, &rm)) ? run_energy_zone_relays(rm, w, onoff) : 0u;
    }
    s_plate_total_w = run_energy_jump_total_w(MAX31856_CHANNEL_COUNT, s_zone_relays, s_plate_w);

    run_energy_sensing_t sensing;
    run_energy_sensing_init(&sensing);
    const size_t count = safety_cfg_store_param_count();
    for (size_t i = 0; i < count; i++) {
        safety_cfg_param_t row;
        memset(&row, 0, sizeof(row));
        if (!safety_cfg_store_get_by_index(i, &row) || !row.set) {
            continue;
        }
        run_energy_sensing_add(&sensing, row.param_id, row.value.u8_val, row.value.f32_val);
    }
    uint8_t ct_mask[MAX31856_CHANNEL_COUNT];
    memset(ct_mask, 0, sizeof(ct_mask));
    for (uint8_t z = 0; z < n && z < MAX31856_CHANNEL_COUNT; z++) {
        uint8_t cm = 0u;
        ct_mask[z] = zones_config_get_ct_mask(z, &cm) ? cm : 0u;
    }
    return run_energy_sensing_covers_heaters((n < MAX31856_CHANNEL_COUNT) ? n : MAX31856_CHANNEL_COUNT, s_zone_relays, ct_mask, sensing.k_ct,
                                             sensing.installed, run_energy_sensing_summed(&sensing));
}

/* Per zone, the fraction of its heater relay(s) that the output stage has commanded ON right now (the relay shadow: the post minimum-on-time,
 * post load-cap, post-PWM state actually written to the expander, so it covers an executor run and the autotune relay phase alike). Zero for
 * every zone while the safety side blocks relays (E-stop, trip, link loss: relay_authority_on_blocked) or heat is not enabled (K4 request not
 * granted), and for a zone the executor reports heat_blocked. On/off zones with a power of their own count like heater zones; without one they count nothing. Aux outputs
 * (spare relays) are in no zone's relay mask and have no nameplate, so they count nothing. */
static void feed_zone_on(const profile_exec_status_t *fst, float *on)
{
    bool blocked[MAX31856_CHANNEL_COUNT];
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        blocked[z] = (fst != NULL) && fst->zones[z].heat_blocked; /* L1: fst is NULL while idle (relay test, zone sweep: the shadow is what counts) */
    }
    const bool heat_ok = run_energy_heat_ok(s_io != NULL, relay_authority_on_blocked(s_link, NULL), heat_enable_is_granted());
    run_energy_zone_on_fractions(MAX31856_CHANNEL_COUNT, s_zone_relays, (s_io != NULL) ? kiln_io_get_relay_shadow(s_io) : 0u, heat_ok, blocked, on);
}

static bool feed_refresh_cb(void *ctx)
{
    (void)ctx;
    return feed_refresh_nameplates();
}

static bool feed_counter_cb(void *ctx, run_energy_counter_t *out)
{
    (void)ctx;
    safety_link_power_energy_t pe;
    if (s_link == NULL || safety_link_get_power_energy_ex(s_link, &pe) != ESP_OK) {
        return false;
    }
    out->valid = pe.valid;
    out->energy_wh = pe.energy_wh;
    out->power_total_w = pe.power_total_w;
    out->calibrated = pe.calibrated;
    out->mains_configured = pe.mains_configured;
    return true;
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
    /* MEDIUM-1: the nameplate/sensing refresh runs before the counter read, inside the host-tested gather. */
    run_energy_gather(&s_gather, run_active, feed_refresh_cb, feed_counter_cb, NULL, &in);
    float on[MAX31856_CHANNEL_COUNT];
    if (run_active) {
        in.run_key = profile_executor_run_key();
        feed_zone_on(fst, on);
    } else {
        /* L1: idle ticks feed the module's Pico-window mirror with the relay-shadow estimate (no energy is accumulated while idle). The nameplates
         * are read at boot (first idle tick) and every RUN_ENERGY_NAMEPLATE_REFRESH_S while idle; a run start re-reads them via the gather. */
        if (!s_idle_plates_known || ++s_idle_plate_age_s >= RUN_ENERGY_NAMEPLATE_REFRESH_S) {
            (void)feed_refresh_nameplates();
            s_idle_plates_known = true;
            s_idle_plate_age_s = 0u;
        }
        feed_zone_on(NULL, on);
    }
    in.zone_count = MAX31856_CHANNEL_COUNT;
    in.zone_on = on;
    in.zone_nameplate_w = s_plate_w;
    in.nameplate_total_w = s_plate_total_w;
    run_energy_tick(&in);
}
