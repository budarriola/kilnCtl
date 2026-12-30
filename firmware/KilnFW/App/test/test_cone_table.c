#include "test_common.h"
#include "../drivers/control/cone_table.h"

#include <math.h>
#include <string.h>

void run_test_cone_table(void)
{
    TEST_SECTION("cone_table");

    /* Known cone/temperature round-trips. */
    {
        float t = 0.0f;
        cone_table_status_t st = cone_table_temp_c_for_cone("6", &t);
        TEST_CHECK(st == CONE_TABLE_OK, "cone '6' lookup -> OK");
        TEST_CHECK_NEAR(t, 1222.2f, 1e-3, "cone '6' -> 1222.2 C");

        int idx = -1;
        st = cone_table_cone_for_temp_c(1222.2f, &idx);
        TEST_CHECK(st == CONE_TABLE_OK, "temp at cone 6 -> OK");
        TEST_CHECK(idx >= 0 && strcmp(cone_table_get(idx)->cone_label, "6") == 0,
                   "temp at cone 6 -> index resolves back to label '6'");

        st = cone_table_temp_c_for_cone("022", &t);
        TEST_CHECK(st == CONE_TABLE_OK, "cone '022' lookup -> OK");
        TEST_CHECK_NEAR(t, 586.1f, 1e-3, "cone '022' -> 586.1 C (lowest cone)");

        st = cone_table_temp_c_for_cone("14", &t);
        TEST_CHECK(st == CONE_TABLE_OK, "cone '14' lookup -> OK");
        TEST_CHECK_NEAR(t, 1365.0f, 1e-3, "cone '14' -> 1365.0 C (highest cone)");

        st = cone_table_temp_c_for_cone("nope", &t);
        TEST_CHECK(st == CONE_TABLE_ERR_INVALID_INPUT, "unknown cone label -> INVALID_INPUT");
    }

    /* The two half-cones Orton's self-supporting chart also publishes
     * (05.5 and 5.5, labelled "05HALF"/"5HALF") -- previously missing from
     * this table, which doubled the credit band at the two most common
     * stoneware targets (cone 6 and cone 05). Pin their presence, their
     * table position between the whole cones either side, and the overall
     * count. */
    {
        float t = 0.0f;
        cone_table_status_t st = cone_table_temp_c_for_cone("05HALF", &t);
        TEST_CHECK(st == CONE_TABLE_OK, "cone '05HALF' lookup -> OK");
        TEST_CHECK_NEAR(t, 1015.0f, 1e-3, "cone '05HALF' -> 1015.0 C");

        st = cone_table_temp_c_for_cone("5HALF", &t);
        TEST_CHECK(st == CONE_TABLE_OK, "cone '5HALF' lookup -> OK");
        TEST_CHECK_NEAR(t, 1203.0f, 1e-3, "cone '5HALF' -> 1203.0 C");

        TEST_CHECK(cone_table_count() == 38, "cone_table_count() == 38 (36 whole cones + 2 half-cones)");

        /* 05HALF sits strictly between cone 06 (997.8) and cone 05
         * (1031.1); 5HALF sits strictly between cone 5 (1186.1) and cone 6
         * (1222.2) -- prove ordering, not just presence. */
        float t_06, t_05half, t_05, t_5, t_5half, t_6;
        cone_table_temp_c_for_cone("06", &t_06);
        cone_table_temp_c_for_cone("05HALF", &t_05half);
        cone_table_temp_c_for_cone("05", &t_05);
        cone_table_temp_c_for_cone("5", &t_5);
        cone_table_temp_c_for_cone("5HALF", &t_5half);
        cone_table_temp_c_for_cone("6", &t_6);
        TEST_CHECK(t_06 < t_05half && t_05half < t_05, "05HALF sits between cones 06 and 05");
        TEST_CHECK(t_5 < t_5half && t_5half < t_6, "5HALF sits between cones 5 and 6");
    }

    /* Out of range both directions. */
    {
        int idx;
        cone_table_status_t st = cone_table_cone_for_temp_c(500.0f, &idx);
        TEST_CHECK(st == CONE_TABLE_ERR_OUT_OF_RANGE_LOW, "cone-for-temp below lowest cone -> OUT_OF_RANGE_LOW");

        /* Above the highest cone is explicitly NOT an error for
         * cone_table_cone_for_temp_c() -- documented behaviour. */
        st = cone_table_cone_for_temp_c(1400.0f, &idx);
        TEST_CHECK(st == CONE_TABLE_OK && idx == cone_table_count() - 1,
                   "cone-for-temp above highest cone -> OK, clamped to top index (documented, not an error)");
    }

    /* NaN/Inf/zero-input guards. */
    {
        float nan_v = NAN;
        float inf_v = INFINITY;
        float out;
        int idx;

        TEST_CHECK(cone_table_cone_for_temp_c(nan_v, &idx) == CONE_TABLE_ERR_INVALID_INPUT,
                   "cone_for_temp_c(NaN) -> INVALID_INPUT");
        TEST_CHECK(cone_table_cone_for_temp_c(inf_v, &idx) == CONE_TABLE_ERR_INVALID_INPUT,
                   "cone_for_temp_c(Inf) -> INVALID_INPUT");
        TEST_CHECK(cone_table_temp_c_for_cone(NULL, &out) == CONE_TABLE_ERR_INVALID_INPUT,
                   "temp_c_for_cone(NULL label) -> INVALID_INPUT");
        TEST_CHECK(cone_table_get(-1) == NULL, "cone_table_get(-1) -> NULL");
        TEST_CHECK(cone_table_get(cone_table_count()) == NULL, "cone_table_get(count) -> NULL (one past end)");
    }
}
