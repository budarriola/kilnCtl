/* Host tests for zone_ct_plan.c: the sweep (always_write=false) and CT setup (always_write=true) planners. */
#include <string.h>

#include "test_common.h"
#include "../drivers/control/zone_ct_plan.h"

static zone_ct_plan_in_t mk(uint8_t mask, uint8_t thermo, bool always)
{
    zone_ct_plan_in_t in;
    memset(&in, 0, sizeof(in));
    in.derived_mask = mask;
    in.thermo_count = thermo;
    in.always_write = always;
    for (uint8_t c = 0; c < 3; c++) {
        in.relay_for_ch[c] = c;
        in.zone_for_ch[c] = c;
    }
    return in;
}

void test_zone_ct_plan(void)
{
    TEST_SECTION("zone_ct_plan -- sweep and CT-setup planning");
    char note[96] = "";
    zone_ct_plan_out_t out;

    /* identity: sweep does not need a write; CT setup always writes. */
    zone_ct_plan_in_t in = mk(0x7, 3, false);
    TEST_CHECK(zone_ct_plan(&in, &out, note, sizeof(note)) && !out.needed, "identity, sweep: no write needed");
    in.always_write = true;
    TEST_CHECK(zone_ct_plan(&in, &out, note, sizeof(note)) && out.needed && out.zone_ch[0] == 0 &&
                   out.zone_ch[1] == 1 && out.zone_ch[2] == 2,
               "identity, always_write: written as identity");

    /* permuted: zone0 on ch1, zone1 on ch0 */
    in = mk(0x7, 3, false);
    in.zone_for_ch[0] = 1;
    in.zone_for_ch[1] = 0;
    TEST_CHECK(zone_ct_plan(&in, &out, note, sizeof(note)) && out.needed && out.zone_ch[0] == 1 &&
                   out.zone_ch[1] == 0 && out.zone_ch[2] == 2,
               "permuted: zone->channel swapped, write needed");

    /* absent zone 2 (only ch0, ch1 carry a CT, 2 zones) */
    in = mk(0x3, 2, false);
    TEST_CHECK(zone_ct_plan(&in, &out, note, sizeof(note)) && !out.needed && out.zone_ch[2] == 2,
               "absent zone, sweep, identity: nothing written, absent zone keeps own index");
    in.always_write = true;
    TEST_CHECK(zone_ct_plan(&in, &out, note, sizeof(note)) && out.needed && out.zone_ch[0] == 0 &&
                   out.zone_ch[1] == 1 && out.zone_ch[2] == 0,
               "absent zone, always_write: parked on a CT-carrying channel, channel 2 has no member");
    /* sweep non-identity keeps the unused-channel rule */
    in = mk(0x3, 2, false);
    in.zone_for_ch[0] = 1;
    in.zone_for_ch[1] = 0;
    TEST_CHECK(zone_ct_plan(&in, &out, note, sizeof(note)) && out.needed && out.zone_ch[2] == 2,
               "absent zone, sweep, remapped: gets the unused channel (unchanged behaviour)");

    /* one CT only */
    in = mk(0x4, 1, true);
    in.zone_for_ch[2] = 0;
    TEST_CHECK(zone_ct_plan(&in, &out, note, sizeof(note)) && out.zone_ch[0] == 2 && out.zone_ch[1] == 2 &&
                   out.zone_ch[2] == 2,
               "one CT on ch2: every zone points at it, ch0/ch1 unfitted");

    /* zone spanning two CTs refused */
    in = mk(0x3, 3, false);
    in.zone_for_ch[1] = 0;
    TEST_CHECK(!zone_ct_plan(&in, &out, note, sizeof(note)) && strstr(note, "spans CT"), "zone on two CTs refused");
    in.always_write = true;
    TEST_CHECK(!zone_ct_plan(&in, &out, note, sizeof(note)), "zone on two CTs refused, always_write too");

    /* present zone with no channel refused */
    in = mk(0x1, 2, true);
    TEST_CHECK(!zone_ct_plan(&in, &out, note, sizeof(note)) && strstr(note, "no CT channel"),
               "present zone without a CT refused");
    /* nothing derived with always_write: refused */
    in = mk(0x0, 0, true);
    TEST_CHECK(!zone_ct_plan(&in, &out, note, sizeof(note)), "no derived channel, always_write: refused");
}
