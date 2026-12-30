// test_sensor_reverify.c -- the "sensor config may not match what was committed" latch.
#include "test_common.h"
#include "tasks/sensor_reverify.h"

void run_test_sensor_reverify(void)
{
    TEST_SECTION("sensor_reverify: latch clears only after configure + consecutive verified samples");
    sensor_reverify_reset_for_test();
    TEST_CHECK(!sensor_reverify_pending(), "clean at boot");

    sensor_reverify_note();
    TEST_CHECK(sensor_reverify_pending(), "note makes it pending");

    // Samples with no configure since the note never clear it (old configure() result).
    for (int i = 0; i < 10; i++) {
        sensor_reverify_on_sample(true);
    }
    TEST_CHECK(sensor_reverify_pending(), "verified samples without a configure after the note do not clear");

    sensor_reverify_on_configure();
    sensor_reverify_on_sample(true);
    TEST_CHECK(sensor_reverify_pending(), "one sample is not enough");
    sensor_reverify_on_sample(false);
    sensor_reverify_on_sample(true);
    TEST_CHECK(sensor_reverify_pending(), "an invalid sample restarts the count");
    sensor_reverify_on_sample(true);
    TEST_CHECK(!sensor_reverify_pending(), "two consecutive verified samples clear it");

    // A note landing mid-verification is never lost.
    sensor_reverify_note();
    sensor_reverify_on_configure();
    sensor_reverify_on_sample(true);
    sensor_reverify_note();
    sensor_reverify_on_sample(true);
    TEST_CHECK(sensor_reverify_pending(), "a note after the configure keeps it pending");
    sensor_reverify_on_configure();
    sensor_reverify_on_sample(true);
    sensor_reverify_on_sample(true);
    TEST_CHECK(!sensor_reverify_pending(), "cleared by a configure after the last note");
    sensor_reverify_reset_for_test();
}
