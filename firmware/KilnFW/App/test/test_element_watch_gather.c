// Host tests for persist/element_watch_feed_gather.c (AGEFW-1R): the REAL gather code (freshness, K4, relay state, sensing parameters, zone configuration,
// the hash input) with fake sources. The feed's tick is replaced by a capture so the plain inputs the gather builds are what is checked.
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/persist/element_watch_store.h"

int g_test_failures = 0;
int g_test_count = 0;

#define element_watch_feed_tick ewg_capture_tick
#include "../drivers/persist/element_watch_feed_gather.c"
#undef element_watch_feed_tick

static ewf_in_t CAP;
static int CAP_N;
void ewg_capture_tick(const ewf_in_t *in)
{
    CAP = *in;
    CAP_N++;
}

/* the file store is not under test here (test_element_watch_feed.c runs the real one): the feed links against these */
ews_read_t element_watch_store_read(ew_rec_t *out) { (void)out; return EWS_READ_ABSENT; }
bool element_watch_store_write(const ew_rec_t *rec, uint32_t gen) { (void)rec; (void)gen; return true; }
bool element_watch_store_erase(void) { return true; }
esp_err_t element_watch_store_erase_for_reset(void) { return ESP_OK; }

/* AGEFW-2: the gather also publishes the event-log entry; the result and the log are fakes here (test_element_watch_text.c covers the decision) */
static int EV_N;
static event_log_severity_t EV_SEV;
static event_log_code_t EV_CODE;
static uint8_t EV_ZONE;
static int32_t EV_ARG;
static char EV_NOTE[32];
esp_err_t event_log_emit(log_store_kind_t k, event_log_severity_t sev, event_log_source_t src, event_log_code_t code, uint8_t zone, int32_t arg, const char *note)
{
    (void)k; (void)src;
    EV_SEV = sev; EV_CODE = code; EV_ZONE = zone; EV_ARG = arg;
    snprintf(EV_NOTE, sizeof(EV_NOTE), "%s", note);
    EV_N++;
    return ESP_OK;
}

/* ---- fake sources ---- */
static bool F_AT_ACTIVE;
static uint64_t F_KEY = 7;
static int32_t F_KILN_ID = 3;
static bool F_LOAD_FAULT;
static uint8_t F_NZ = 3, F_RELAY[3] = {1, 2, 4}, F_THERMO[3] = {1, 2, 4}, F_CT[3] = {1, 2, 4};
static safety_link_status_t F_ST;
static safety_cfg_param_t F_ROWS[16];
static size_t F_NROWS;
static uint8_t F_SHADOW;
static int F_LINK_DUMMY, F_IO_DUMMY;
static bool F_NO_IO;

uint64_t hal_time_now_us(void) { return 123456789ull; }
bool autotune_engine_is_active(void) { return F_AT_ACTIVE; }
uint64_t profile_executor_run_key(void) { return F_KEY; }
int32_t kiln_cfg_store_get_active_id(void) { return F_KILN_ID; }
bool zones_config_get_load_fault(zones_cfg_load_fault_t *out) { (void)out; return F_LOAD_FAULT; }
uint8_t zones_config_get_thermo_count(void) { return F_NZ; }
bool zones_config_get_relay_mask(uint8_t z, uint8_t *m) { *m = F_RELAY[z]; return true; }
bool zones_config_get_thermo_mask(uint8_t z, uint8_t *m) { *m = F_THERMO[z]; return true; }
bool zones_config_get_ct_mask(uint8_t z, uint8_t *m) { *m = F_CT[z]; return true; }
SafetyLinkClass *run_energy_feed_get_link(void) { return (SafetyLinkClass *)&F_LINK_DUMMY; }
const kiln_io_t *run_energy_feed_get_io(void) { return F_NO_IO ? NULL : (const kiln_io_t *)&F_IO_DUMMY; }
esp_err_t safety_link_get_status(SafetyLinkClass *l, safety_link_status_t *o) { (void)l; *o = F_ST; return ESP_OK; }
uint8_t kiln_io_get_relay_shadow(const kiln_io_t *io) { (void)io; return F_SHADOW; }
bool relay_authority_on_blocked(SafetyLinkClass *s, uint32_t *src) { (void)s; if (src) *src = 0; return false; }
bool heat_enable_is_granted(void) { return true; }
size_t safety_cfg_store_param_count(void) { return F_NROWS; }
bool safety_cfg_store_get_by_index(size_t i, safety_cfg_param_t *o) { if (i >= F_NROWS) return false; *o = F_ROWS[i]; return true; }

static void row_u8(uint16_t id, uint8_t v)
{
    memset(&F_ROWS[F_NROWS], 0, sizeof(F_ROWS[0]));
    F_ROWS[F_NROWS].param_id = id;
    F_ROWS[F_NROWS].set = true;
    F_ROWS[F_NROWS].value.u8_val = v;
    F_NROWS++;
}
static void row_f(uint16_t id, float v)
{
    memset(&F_ROWS[F_NROWS], 0, sizeof(F_ROWS[0]));
    F_ROWS[F_NROWS].param_id = id;
    F_ROWS[F_NROWS].set = true;
    F_ROWS[F_NROWS].value.f32_val = v;
    F_NROWS++;
}

static profile_exec_status_t FST;

static void world(float k0, float k1, float k2)
{
    F_AT_ACTIVE = false;
    F_KEY = 7;
    F_KILN_ID = 3;
    F_LOAD_FAULT = false;
    F_NZ = 3;
    const uint8_t r[3] = {1, 2, 4};
    memcpy(F_RELAY, r, 3); memcpy(F_THERMO, r, 3); memcpy(F_CT, r, 3);
    memset(&F_ST, 0, sizeof(F_ST));
    F_ST.link_up = true;
    F_ST.age_ms = 500;
    F_ST.flags = SAFETY_FLAG_RELAY;
    F_ST.current_a[0] = 10.0f; F_ST.current_a[1] = 11.0f; F_ST.current_a[2] = 12.0f;
    F_SHADOW = 0x7u;
    F_NO_IO = false;
    F_NROWS = 0;
    row_u8(RUN_ENERGY_PARAM_CT_INSTALLED, 1);
    row_f(RUN_ENERGY_PARAM_K_CT_BASE, k0);
    row_f(RUN_ENERGY_PARAM_K_CT_BASE + 1, k1);
    row_f(RUN_ENERGY_PARAM_K_CT_BASE + 2, k2);
    memset(&FST, 0, sizeof(FST));
    FST.state = PROFILE_EXEC_RUNNING;
    for (int z = 0; z < 3; z++) {
        FST.zones[z].active = true;
        FST.zones[z].actual_valid = true;
        FST.zones[z].actual_c = 300.0f + (float)z;
    }
}

static const ewf_in_t *run_gather(void)
{
    element_watch_feed_service(&FST);
    return &CAP;
}

static void test_inputs(void)
{
    TEST_SECTION("what the gather hands the feed");
    world(0.1f, 0.1f, 0.1f);
    const ewf_in_t *in = run_gather();
    TEST_CHECK(in->run == EWF_RUN_RUNNING && in->k4_on && in->relay_known && in->cfg_known && in->run_key == 7u, "run state, K4, relay shadow present, configuration known, run key");
    TEST_CHECK(in->zone[0].eligible && in->zone[1].eligible && in->zone[2].eligible, "three commissioned own channels are eligible");
    TEST_CHECK(in->zone[0].amps_fresh && fabsf(in->zone[1].amps - 11.0f) < 1e-4f && in->zone[2].temp_valid && fabsf(in->zone[2].temp_c - 302.0f) < 1e-4f, "amps, freshness and temperature per zone");
    TEST_CHECK(in->zone[0].relay_on && in->zone[2].relay_on, "all relays of the zone on in the shadow: on");
    TEST_CHECK(in->zone_hash[0] != 0u && in->zone_hash[0] != in->zone_hash[1] && in->zone_hash[1] != in->zone_hash[2], "each zone has its own non-zero hash");

    F_SHADOW = 0x5u; /* zone 1's relay off */
    in = run_gather();
    TEST_CHECK(in->zone[0].relay_on && !in->zone[1].relay_on && in->zone[2].relay_on, "a zone whose relay is off in the shadow is not on");
    F_SHADOW = 0x7u;

    F_ST.age_ms = 3001;
    in = run_gather();
    TEST_CHECK(!in->k4_on && !in->zone[0].amps_fresh, "a link older than 3 s: no fresh current and K4 not trusted");
    F_ST.age_ms = 500;
    F_ST.flags = 0;
    in = run_gather();
    TEST_CHECK(!in->k4_on && in->zone[0].amps_fresh, "K4 off: not on, the current itself still fresh");
    F_ST.flags = SAFETY_FLAG_RELAY;
    F_ST.link_up = false;
    in = run_gather();
    TEST_CHECK(!in->k4_on && !in->zone[0].amps_fresh, "link down: nothing fresh");
    F_ST.link_up = true;
    F_ST.current_a[1] = NAN;
    in = run_gather();
    TEST_CHECK(!in->zone[1].amps_fresh && in->zone[0].amps_fresh, "a non-finite channel spoils only its zone");
    F_ST.current_a[1] = 11.0f;
    F_NO_IO = true;
    in = run_gather();
    TEST_CHECK(!in->relay_known, "no relay shadow source: relay state unknown");
    F_NO_IO = false;
    F_AT_ACTIVE = true;
    in = run_gather();
    TEST_CHECK(in->autotune, "autotune engine active is reported");
    F_AT_ACTIVE = false;
    FST.profile_id = PROFILE_EXEC_AT_PROFILE_ID;
    in = run_gather();
    TEST_CHECK(in->autotune, "the autotune profile is reported");
    FST.profile_id = 0;
}

static void test_failed_load(void)
{
    TEST_SECTION("a failed zone configuration load is unknown, not another kiln");
    world(0.1f, 0.1f, 0.1f);
    const uint32_t h0 = run_gather()->zone_hash[0];
    F_LOAD_FAULT = true;
    const ewf_in_t *in = run_gather();
    TEST_CHECK(!in->cfg_known, "load fault: the configuration is not known (the feed clears nothing)");
    F_LOAD_FAULT = false;
    F_NZ = 0;
    in = run_gather();
    TEST_CHECK(!in->cfg_known, "no zones: not known");
    F_NZ = 3;
    TEST_CHECK(run_gather()->cfg_known && CAP.zone_hash[0] == h0, "back to normal: the same hash as before");
}

static void test_hash_inputs(void)
{
    TEST_SECTION("the zone hash follows relays, thermocouple and channels, not the configuration id");
    world(0.1f, 0.1f, 0.1f);
    const uint32_t h0 = run_gather()->zone_hash[0], h1 = CAP.zone_hash[1];
    F_KILN_ID = 4;
    TEST_CHECK(run_gather()->zone_hash[0] == h0, "another active configuration id (save as) keeps every zone's hash");
    F_KILN_ID = 3;
    F_THERMO[0] = 8;
    run_gather();
    TEST_CHECK(CAP.zone_hash[0] != h0 && CAP.zone_hash[1] == h1, "a re-mapped thermocouple changes only its zone");
    F_THERMO[0] = 1;
    F_NZ = 2;
    run_gather();
    TEST_CHECK(CAP.zone_hash[0] == h0 && CAP.zone_hash[1] == h1 && CAP.zone_hash[2] == 0u, "a lower zone count keeps the others' hashes and zeroes the absent zone");
}

static void test_sensor_factor_and_channels(void)
{
    TEST_SECTION("sensor factor, a zone with two channels, shared and uncommissioned channels");
    world(0.1f, 0.1f, 0.1f);
    const float c0 = run_gather()->zone[0].cal;
    TEST_CHECK(c0 > 0.0f, "a commissioned zone has a factor");
    world(0.2f, 0.1f, 0.1f);
    run_gather();
    TEST_CHECK(fabsf(CAP.zone[0].cal / c0 - 0.5f) < 0.01f && fabsf(CAP.zone[1].cal - c0) < 1e-3f * c0, "a doubled k_ct halves the factor of that zone only");
    world(0.1f, 0.1f, 0.1f);
    row_f(0x030Bu, 1.43f); /* a front-end gain row for channel 0 */
    run_gather();
    TEST_CHECK(fabsf(CAP.zone[0].cal / c0 - 0.715f / 1.43f) < 0.01f, "the front-end gain enters the factor");
    world(0.1f, 0.1f, 0.1f);
    F_CT[0] = 0x3u; /* zone 0 reads channels 0 and 1; channel 1 was zone 1's */
    F_CT[1] = 0x4u; F_CT[2] = 0x0u;
    run_gather();
    TEST_CHECK(CAP.zone[0].eligible && fabsf(CAP.zone[0].amps - 21.0f) < 1e-4f, "a zone with two channels sums their current");
    world(0.1f, 0.1f, 0.1f);
    F_CT[0] = 0x3u; /* channel 1 now shared with zone 1 (ct 2) */
    run_gather();
    TEST_CHECK(!CAP.zone[0].eligible && !CAP.zone[1].eligible && CAP.zone[2].eligible, "a channel shared by two zones is nobody's current");
    world(0.1f, 0.0f, 0.1f);
    run_gather();
    TEST_CHECK(CAP.zone[0].eligible && !CAP.zone[1].eligible && CAP.zone[1].cal == 0.0f, "an uncommissioned channel (k_ct 0) rules out only its zone");
    world(0.1f, 0.1f, 0.1f);
    F_NROWS = 0; /* no sensing rows at all: not installed */
    run_gather();
    TEST_CHECK(!CAP.zone[0].eligible && !CAP.zone[1].eligible, "sensing not installed: nothing eligible");
}

/* The event-log wiring: the stored result right after a restart is no change, one entry per change, none on the ticks after it. */
static void test_event_entries(void)
{
    TEST_SECTION("one event-log entry per change");
    world(0.1f, 0.1f, 0.1f);
    FST.state = PROFILE_EXEC_IDLE;
    for (int i = 0; i < 3; i++) run_gather();
    EV_N = 0;
    memset(&s_ev_mem, 0, sizeof(s_ev_mem)); /* as after a restart */
    ew_out_t o;
    memset(&o, 0, sizeof(o));
    o.state = EW_ST_STEP; o.zone = 1; o.zones = 2; o.percent = 40;
    element_watch_state_publish(&o);
    for (int i = 0; i < 20; i++) run_gather();
    TEST_CHECK(EV_N == 0, "a warning that was stored before the restart: no entry");
    o.state = EW_ST_NORMAL; o.zone = o.zones = o.percent = 0;
    element_watch_state_publish(&o);
    for (int i = 0; i < 20; i++) run_gather();
    TEST_CHECK(EV_N == 1 && EV_SEV == EVENT_LOG_SEV_INFO && EV_CODE == EVENT_CODE_SYS_ELEMENTS && EV_ZONE == EVENT_LOG_ZONE_NONE && strcmp(EV_NOTE, "elements ok") == 0, "back to normal: one INFO entry in 20 ticks");
    o.state = EW_ST_ZONE_WEAKER; o.zone = 2; o.percent = 30;
    element_watch_state_publish(&o);
    for (int i = 0; i < 20; i++) run_gather();
    TEST_CHECK(EV_N == 2 && EV_SEV == EVENT_LOG_SEV_WARN && EV_ZONE == 2 && EV_ARG == 30 && strcmp(EV_NOTE, "weak z3 -30%") == 0, "one zone weaker: one WARN entry with zone and percent in 20 ticks");
}

int main(void)
{
    test_inputs();
    test_failed_load();
    test_hash_inputs();
    test_sensor_factor_and_channels();
    test_event_entries();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures ? 1 : 0;
}
