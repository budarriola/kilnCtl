#include "element_watch_feed_gather.h"

#include <math.h>
#include <string.h>

#include "autotune_engine.h"
#include "element_watch_feed.h"
#include "element_watch_state.h"
#include "element_watch_text.h"
#include "event_log.h"
#include "kiln_cfg_store.h"
#include "profile_executor.h"
#include "esp_attr.h"
#include "hal_time.h"
#include "heat_enable.h"
#include "kiln_io.h"
#include "relay_authority.h"
#include "run_energy.h"
#include "run_energy_feed.h"
#include "safety_cfg_store.h"
#include "safety_link.h"
#include "zones_config_accessors.h"

#if defined(__GNUC__)
#define EWG_NOINLINE __attribute__((noinline))
#else
#define EWG_NOINLINE __declspec(noinline)
#endif
#define EWG_CT_MAX_AGE_MS 3000u /* the same freshness limit the executor's current evidence uses */

/* Scratch in PSRAM (the telemetry task's stack is at its ceiling): the status copy, one parameter row, the sensing summary and the feed input. */
static EXT_RAM_BSS_ATTR ewf_in_t s_in;
static EXT_RAM_BSS_ATTR safety_link_status_t s_st;
static EXT_RAM_BSS_ATTR run_energy_sensing_t s_sensing;
static EXT_RAM_BSS_ATTR safety_cfg_param_t s_row;
static EXT_RAM_BSS_ATTR float s_gain[3], s_ct_gain[3]; /* front-end gain and end-to-end amps correction per channel, 0 = not set */

/* Sensing parameters (installed, k_ct, topology) from the committed rows. */
static EWG_NOINLINE void ewg_read_sensing(void)
{
    run_energy_sensing_init(&s_sensing);
    memset(s_gain, 0, sizeof(s_gain));
    memset(s_ct_gain, 0, sizeof(s_ct_gain));
    uint8_t ct_calibrated = 0u;
    const size_t count = safety_cfg_store_param_count();
    for (size_t i = 0; i < count; i++) {
        memset(&s_row, 0, sizeof(s_row));
        if (!safety_cfg_store_get_by_index(i, &s_row) || !s_row.set) continue;
        const uint16_t id = s_row.param_id;
        run_energy_sensing_add(&s_sensing, id, s_row.value.u8_val, s_row.value.f32_val);
        if (id >= 0x030Bu && id <= 0x030Du) s_gain[id - 0x030Bu] = s_row.value.f32_val;
        else if (id >= 0x0310u && id <= 0x0312u) s_ct_gain[id - 0x0310u] = s_row.value.f32_val;
        else if (id >= 0x0316u && id <= 0x0318u && s_row.value.u8_val != 0u) ct_calibrated |= (uint8_t)(1u << (id - 0x0316u));
    }
    for (uint8_t c = 0; c < 3u; c++)
        if (!(ct_calibrated & (1u << c))) s_ct_gain[c] = 0.0f; /* the Pico applies it only when calibrated */
}

static EWG_NOINLINE void ewg_fill(const profile_exec_status_t *fst)
{
    memset(&s_in, 0, sizeof(s_in));
    s_in.now_ms = (uint32_t)(hal_time_now_us() / 1000u);
    switch (fst->state) {
    case PROFILE_EXEC_RUNNING: s_in.run = EWF_RUN_RUNNING; break;
    case PROFILE_EXEC_PAUSED: s_in.run = EWF_RUN_PAUSED; break;
    case PROFILE_EXEC_DONE: s_in.run = EWF_RUN_DONE; break;
    case PROFILE_EXEC_FAULTED: s_in.run = EWF_RUN_FAULTED; break;
    default: s_in.run = EWF_RUN_IDLE; break;
    }
    s_in.autotune = autotune_engine_is_active() || fst->profile_id == PROFILE_EXEC_AT_PROFILE_ID;

    SafetyLinkClass *link = run_energy_feed_get_link();
    const kiln_io_t *io = run_energy_feed_get_io();
    s_in.relay_known = io != NULL;
    bool link_ok = false;
    memset(&s_st, 0, sizeof(s_st));
    if (link != NULL && safety_link_get_status(link, &s_st) == ESP_OK) {
        link_ok = true;
    }
    const bool link_fresh = link_ok && s_st.link_up && s_st.age_ms != SAFETY_LINK_AGE_NEVER && (uint32_t)s_st.age_ms <= EWG_CT_MAX_AGE_MS;
    s_in.k4_on = link_fresh && (s_st.flags & SAFETY_FLAG_RELAY) != 0u;
    ewg_read_sensing();

    const uint8_t n = zones_config_get_thermo_count();
    const uint8_t nz = n < EW_MAX_ZONES ? n : (uint8_t)EW_MAX_ZONES;
    uint8_t relay[EW_MAX_ZONES] = {0}, thermo[EW_MAX_ZONES] = {0}, ct[EW_MAX_ZONES] = {0};
    for (uint8_t z = 0; z < nz; z++) {
        uint8_t m = 0;
        if (zones_config_get_relay_mask(z, &m)) relay[z] = (uint8_t)(m & 0x0Fu);
        m = 0;
        if (zones_config_get_thermo_mask(z, &m)) thermo[z] = m;
        m = 0;
        if (zones_config_get_ct_mask(z, &m)) ct[z] = (uint8_t)(m & 0x7u);
    }
    /* A zone configuration that could not be loaded this boot runs on defaults: unknown, not "another kiln" (the record must survive it). */
    s_in.cfg_known = nz != 0u && !zones_config_get_load_fault(NULL);
    s_in.run_key = profile_executor_run_key();
    for (uint8_t z = 0; z < nz; z++) s_in.zone_hash[z] = element_watch_zone_hash(z, relay[z], thermo[z], ct[z]);

    const bool heat_ok = run_energy_heat_ok(io != NULL, relay_authority_on_blocked(link, NULL), heat_enable_is_granted());
    bool blocked[EW_MAX_ZONES];
    float on[EW_MAX_ZONES];
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++) blocked[z] = fst->zones[z].heat_blocked;
    run_energy_zone_on_fractions(EW_MAX_ZONES, relay, io != NULL ? kiln_io_get_relay_shadow(io) : 0u, heat_ok, blocked, on);

    for (uint8_t z = 0; z < nz; z++) {
        ewf_zone_in_t *zi = &s_in.zone[z];
        const bool ok = element_watch_zone_eligible(z, nz, s_sensing.installed, run_energy_sensing_summed(&s_sensing), ct, relay, s_sensing.k_ct);
        zi->eligible = ok;
        zi->relay_on = on[z] >= 0.999f;
        float sum = 0.0f;
        bool finite = link_fresh;
        for (uint8_t c = 0; c < 3u; c++)
            if (ct[z] & (1u << c)) {
                if (!isfinite(s_st.current_a[c])) finite = false;
                sum += s_st.current_a[c];
            }
        zi->amps_fresh = ok && finite;
        zi->amps = sum;
        zi->cal = ok ? element_watch_zone_cal(ct[z], s_sensing.k_ct, s_gain, s_ct_gain) : 0.0f;
        zi->temp_valid = fst->zones[z].active && fst->zones[z].actual_valid && isfinite(fst->zones[z].actual_c);
        zi->temp_c = fst->zones[z].actual_c;
        zi->faulted = fst->zones[z].faulted;
    }
}

/* AGEFW-2: one event-log entry when the published result changes to a warning state or back (element_watch_text_event_due decides; the first look after
 * boot only learns the state). PSRAM statics: this runs on the telemetry task, whose stack is at its ceiling. */
static EXT_RAM_BSS_ATTR ew_event_mem_t s_ev_mem;
static EXT_RAM_BSS_ATTR ew_out_t s_ev_out;
static EXT_RAM_BSS_ATTR char s_ev_note[EVENT_LOG_NOTE_LEN];

static EWG_NOINLINE void ewg_event(void)
{
    const bool avail = element_watch_get(&s_ev_out);
    bool warn = false;
    uint8_t zone = EVENT_LOG_ZONE_NONE;
    int32_t arg = 0;
    memset(s_ev_note, 0, sizeof(s_ev_note));
    if (!element_watch_text_event_due(&s_ev_mem, avail, &s_ev_out, &warn, &zone, &arg, s_ev_note, sizeof(s_ev_note))) return;
    (void)event_log_emit(LOG_STORE_KIND_FIRING, warn ? EVENT_LOG_SEV_WARN : EVENT_LOG_SEV_INFO, EVENT_LOG_SRC_SYSTEM, EVENT_CODE_SYS_ELEMENTS, zone, arg,
                         s_ev_note);
}

void element_watch_feed_service(const profile_exec_status_t *fst)
{
    ewg_fill(fst);
    element_watch_feed_tick(&s_in);
    ewg_event();
}
