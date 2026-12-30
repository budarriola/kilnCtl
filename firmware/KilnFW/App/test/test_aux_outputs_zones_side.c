// Zones-side half of WP-1 of docs/SPARE_RELAY_ONOFF_PLAN.md. Lives in the zones
// host-test executable (test_zones_http.c's) because that is the one that links
// the real zones_config_json.c and kiln_scope_cfg_files.c:
//   - zones_config_json_validate() refuses a candidate whose zone relay_mask
//     claims a relay an enabled aux output owns, but ONLY once a provider is
//     registered (so a boot load that runs before the aux store reconciles is
//     never refused over a pre-existing conflict);
//   - the factory-reset "kiln" scope deletes aux_out.dat.
#include <string.h>

#include "test_common.h"

#include "aux_outputs_cfg.h"
#include "cfg_fs.h"
#include "autotune_az_persist.h"
#include "kiln_scope_cfg_files.h"
#include "kiln_io.h"
#include "zones_config_json.h"

static uint8_t s_fake_aux_mask = 0;
static uint8_t fake_aux_provider(void) { return s_fake_aux_mask; }

static void make_valid_cfg(zones_cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    c->version = ZONES_CFG_VERSION;
    c->thermo_count = 2;
    c->relay_count = 4;
    c->timing_profile_count = 1;
    c->zones[0].relay_mask = 0x01;
    c->zones[1].relay_mask = 0x02;
    c->zones[0].thermo_mask = 0x01;
    c->zones[1].thermo_mask = 0x02;
}

static void test_validate_hook(void)
{
    TEST_SECTION("zones_config_json_validate: aux-conflict hook (provider-gated)");
    zones_config_json_set_aux_enabled_provider(NULL);
    zones_cfg_t c;
    const char *why = NULL;
    make_valid_cfg(&c);
    TEST_CHECK(zones_config_json_validate(&c, &why), "baseline candidate validates with no provider registered");

    /* Boot-load safety: even with an aux claiming a zone's relay, NO provider -> not refused. */
    s_fake_aux_mask = 0x02;
    TEST_CHECK(zones_config_json_validate(&c, &why), "no provider: a pre-existing conflict never fails a load");

    zones_config_json_set_aux_enabled_provider(fake_aux_provider);
    why = NULL;
    TEST_CHECK(!zones_config_json_validate(&c, &why), "provider registered: zone claiming an aux-owned relay refused");
    TEST_CHECK(why != NULL && strstr(why, "aux") != NULL, "refusal reason names the aux conflict");

    s_fake_aux_mask = 0x0C; /* relays 3,4 are aux; zones own 1,2 */
    TEST_CHECK(zones_config_json_validate(&c, &why), "disjoint aux/zone sets validate");

    s_fake_aux_mask = 0x08;
    c.zones[1].relay_mask = 0x08; /* zone 1 now claims relay 4 */
    TEST_CHECK(!zones_config_json_validate(&c, &why), "zone claiming relay 4 refused when relay 4 is aux");

    /* A zone slot past thermo_count is unused and must not count (same rule as zone_owned_relay_mask). */
    make_valid_cfg(&c);
    c.zones[2].relay_mask = 0x08;
    TEST_CHECK(zones_config_json_validate(&c, &why), "unused trailing zone slot is not a claim");

    s_fake_aux_mask = 0;
    zones_config_json_set_aux_enabled_provider(NULL);
}

static void test_zone_relay_overlap(void)
{
    TEST_SECTION("B1: two zones may not share a relay; K4 is never a zone relay");
    zones_config_json_set_aux_enabled_provider(NULL);
    zones_cfg_t c;
    const char *why = NULL;
    make_valid_cfg(&c);
    TEST_CHECK(zones_config_json_validate(&c, &why), "disjoint zone relays validate");
    c.zones[1].relay_mask = 0x03; /* shares relay 1 with zone 1 */
    TEST_CHECK(!zones_config_json_validate(&c, &why), "two zones on one relay refused");
    TEST_CHECK(why != NULL && strcmp(why, "K3/J8 is assigned to zone 1 and zone 2") == 0,
               "refusal message names the relay and both zones");
    make_valid_cfg(&c);
    c.zones[2].relay_mask = 0x02;
    c.thermo_count = 3;
    TEST_CHECK(!zones_config_json_validate(&c, &why) && strstr(why, "K5/J11 is assigned to zone 2 and zone 3"),
               "overlap between zones 2 and 3 named");
    /* H1: the load-tolerant validate accepts a stored overlap that the strict one refuses, and the
     * load-conflict message still reports it (so a firing start can refuse). */
    char mbuf[96];
    make_valid_cfg(&c);
    c.zones[1].relay_mask = 0x03;
    TEST_CHECK(!zones_config_json_validate(&c, &why), "strict validate refuses the overlap");
    TEST_CHECK(zones_config_json_validate_load_tolerant(&c, &why), "H1: load-tolerant validate accepts a stored overlap");
    TEST_CHECK(zones_config_json_load_conflict_message(&c, mbuf, sizeof(mbuf)) != NULL, "H1: the tolerated overlap is still reported");
    c.zones[1].relay_mask = 0x02;
    TEST_CHECK(zones_config_json_load_conflict_message(&c, mbuf, sizeof(mbuf)) == NULL, "H1: no overlap, no conflict message");
    c.zones[0].max_temp_c = 999999.0f;
    TEST_CHECK(!zones_config_json_validate_load_tolerant(&c, &why), "H1: load-tolerant still rejects an out-of-range field");
    make_valid_cfg(&c);
    c.zones[2].relay_mask = 0x01; /* trailing unused slot */
    TEST_CHECK(zones_config_json_validate(&c, &why), "unused trailing slot never overlaps");
    make_valid_cfg(&c);
    c.zones[0].relay_mask = 0x0F; /* one zone, several relays is fine */
    c.thermo_count = 1;
    TEST_CHECK(zones_config_json_validate(&c, &why), "one zone owning several relays is allowed");
    /* K4 (RP2040-only) can never be in a relay_mask: relay_count is capped at KILN_IO_RELAY_COUNT (4,
     * bits 0..3 are the four ESP-driven relays), so a bit above that or a relay_count of 5 is refused. */
    make_valid_cfg(&c);
    c.zones[0].relay_mask = 0x10;
    TEST_CHECK(!zones_config_json_validate(&c, &why), "relay bit beyond the four ESP relays (K4) refused");
    make_valid_cfg(&c);
    c.relay_count = (uint8_t)(KILN_IO_RELAY_COUNT + 1);
    TEST_CHECK(!zones_config_json_validate(&c, &why), "relay_count above KILN_IO_RELAY_COUNT refused");
    TEST_CHECK(KILN_IO_RELAY_COUNT == 4, "KILN_IO_RELAY_COUNT pinned at 4 (K4 is Pico-only)");
}

static void test_kiln_scope_lists_aux_file(void)
{
    TEST_SECTION("factory-reset kiln scope names aux_out.dat");
    size_t n = 0;
    const char *const *paths = kiln_scope_cfg_files_list(&n);
    bool found = false;
    for (size_t i = 0; i < n; i++) {
        if (strcmp(paths[i], AUX_OUTPUTS_FILE_PATH) == 0) {
            found = true;
        }
    }
    TEST_CHECK(found, "kKilnScopeFiles includes AUX_OUTPUTS_FILE_PATH");
}

/* kiln_scope_cfg_files.c deletes the persisted all-zones autotune result through autotune_az_persist.c (flash hop, not linked here) */
esp_err_t autotune_az_persist_erase_for_reset(void)
{
    return cfg_fs_delete(AZ_PERSIST_FILE_PATH);
}

/* kiln_scope_cfg_files.c deletes the element ageing record through element_watch_store.c (flash hop, not linked here): same file, same delete */
esp_err_t element_watch_store_erase_for_reset(void)
{
    return cfg_fs_delete("elem_watch.bin");
}

void run_test_aux_outputs_zones_side(void)
{
    test_validate_hook();
    test_zone_relay_overlap();
    test_kiln_scope_lists_aux_file();
}
