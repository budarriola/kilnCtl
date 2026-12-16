// Host test for drivers/control/own_tc_start_gate.h (AT-19/AT-24).
#include "test_common.h"
#include "../drivers/control/own_tc_start_gate.h"
#include "../drivers/control/zone_tc_start_gate.h"

void run_test_own_tc_start_gate(void)
{
    TEST_SECTION("AT-24: new start refused while the Pico own TC is faulted");
    TEST_CHECK(own_tc_start_must_refuse(true, 0u, THERMO_FAULT_OPEN), "OPEN refuses");
    TEST_CHECK(own_tc_start_must_refuse(true, 0u, THERMO_FAULT_OVUV), "OVUV refuses");
    TEST_CHECK(own_tc_start_must_refuse(true, 0u, THERMO_FAULT_TCRANGE), "TCRANGE refuses");
    TEST_CHECK(!own_tc_start_must_refuse(true, 0u, 0u), "healthy TC does not refuse");
    TEST_CHECK(!own_tc_start_must_refuse(true, 0u, THERMO_FAULT_CJHIGH), "cold-junction-only bit is S12's job, not refused");
    TEST_CHECK(!own_tc_start_must_refuse(true, SAFETY_FLAG_TC_NOT_INSTALLED, THERMO_FAULT_OPEN), "not_installed never refuses");
    TEST_CHECK(!own_tc_start_must_refuse(false, 0u, THERMO_FAULT_OPEN), "link down: other interlocks decide");

    TEST_SECTION("decision 70: a faulted zone thermocouple refuses the start");
    {
        const uint8_t tm[ZONE_TC_START_ZONES] = { 0x01, 0x02, 0x04, 0x00 };
        bool ok[ZONE_TC_START_CHANNELS] = { true, true, true, true, true };
        TEST_CHECK(zone_tc_start_first_bad_zone(0x07, tm, ok) == -1, "healthy zones do not refuse");
        ok[1] = false;
        TEST_CHECK(zone_tc_start_first_bad_zone(0x07, tm, ok) == 1, "a faulted zone TC refuses and names the zone");
        TEST_CHECK(zone_tc_start_first_bad_zone(0x05, tm, ok) == -1, "a zone the profile does not use is not checked");
        ok[1] = true;
        ok[2] = false;
        TEST_CHECK(zone_tc_start_first_bad_zone(0x07, tm, ok) == 2, "the lowest bad zone is named");
        const uint8_t tj[ZONE_TC_START_ZONES] = { 0x08, 0x02, 0x04, 0x00 }; /* zone 0 uses the Pico J7 safety TC (virtual channel 3) */
        bool okj[ZONE_TC_START_CHANNELS] = { true, true, true, false, true };
        TEST_CHECK(zone_tc_start_first_bad_zone(0x01, tj, okj) == 0, "a faulted Pico J7 TC used as a zone refuses");
        okj[3] = true;
        TEST_CHECK(zone_tc_start_first_bad_zone(0x01, tj, okj) == -1, "a healthy J7 zone does not refuse");
        const uint8_t tn[ZONE_TC_START_ZONES] = { 0x00, 0x02, 0x04, 0x00 }; /* an on/off zone has no thermocouple */
        bool okn[ZONE_TC_START_CHANNELS] = { false, true, true, true, true };
        TEST_CHECK(zone_tc_start_first_bad_zone(0x01, tn, okn) == -1, "a zone with no thermocouple is skipped (disabled TC)");
        const uint8_t tx[ZONE_TC_START_ZONES] = { 0x03, 0x00, 0x00, 0x00 }; /* a two-channel legacy mask: either bad channel refuses */
        bool okx[ZONE_TC_START_CHANNELS] = { true, false, true, true, true };
        TEST_CHECK(zone_tc_start_first_bad_zone(0x01, tx, okx) == 0, "any bad channel of a multi-channel mask refuses");
    }
}
