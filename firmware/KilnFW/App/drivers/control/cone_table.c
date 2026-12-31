#include "cone_table.h"

#include <math.h>
#include <string.h>

// Orton self-supporting cone equivalents at 108 F/hr (60 C/hr), converted
// from Orton's published Fahrenheit chart to Celsius. See cone_table.h for
// the source and heating-rate rationale. Spacing is intentionally
// non-uniform -- do not smooth or re-round these.
static const cone_table_entry_t s_cones[CONE_TABLE_COUNT] = {
    {"022", 586.1f},
    {"021", 600.0f},
    {"020", 626.1f},
    {"019", 677.8f},
    {"018", 715.0f},
    {"017", 737.8f},
    {"016", 772.2f},
    {"015", 791.1f},
    {"014", 807.2f},
    {"013", 837.2f},
    {"012", 861.1f},
    {"011", 875.0f},
    {"010", 902.8f},
    {"09", 920.0f},
    {"08", 942.2f},
    {"07", 976.1f},
    {"06", 997.8f},
    {"05HALF", 1015.0f},
    {"05", 1031.1f},
    {"04", 1062.8f},
    {"03", 1086.1f},
    {"02", 1102.2f},
    {"01", 1118.9f},
    {"1", 1137.2f},
    {"2", 1142.2f},
    {"3", 1152.2f},
    {"4", 1162.2f},
    {"5", 1186.1f},
    {"5HALF", 1203.0f},
    {"6", 1222.2f},
    {"7", 1238.9f},
    {"8", 1248.9f},
    {"9", 1260.0f},
    {"10", 1285.0f},
    {"11", 1293.9f},
    {"12", 1306.1f},
    {"13", 1331.1f},
    {"14", 1365.0f},
};

static bool is_finite_f(float v)
{
    return !isnan(v) && !isinf(v);
}

int cone_table_count(void)
{
    return CONE_TABLE_COUNT;
}

const cone_table_entry_t *cone_table_get(int index)
{
    if (index < 0 || index >= CONE_TABLE_COUNT) {
        return NULL;
    }
    return &s_cones[index];
}

cone_table_status_t cone_table_temp_c_for_cone(const char *cone_label, float *out_temp_c)
{
    if (cone_label == NULL || out_temp_c == NULL) {
        return CONE_TABLE_ERR_INVALID_INPUT;
    }
    for (int i = 0; i < CONE_TABLE_COUNT; i++) {
        if (strcmp(s_cones[i].cone_label, cone_label) == 0) {
            *out_temp_c = s_cones[i].temp_c;
            return CONE_TABLE_OK;
        }
    }
    return CONE_TABLE_ERR_INVALID_INPUT;
}

cone_table_status_t cone_table_cone_for_temp_c(float temp_c, int *out_index)
{
    if (out_index == NULL || !is_finite_f(temp_c)) {
        return CONE_TABLE_ERR_INVALID_INPUT;
    }
    if (temp_c < s_cones[0].temp_c) {
        return CONE_TABLE_ERR_OUT_OF_RANGE_LOW;
    }
    // Hottest cone whose equivalent temperature is <= temp_c. Table is
    // sorted ascending by construction, so walk from the top down.
    for (int i = CONE_TABLE_COUNT - 1; i >= 0; i--) {
        if (temp_c >= s_cones[i].temp_c) {
            *out_index = i;
            return CONE_TABLE_OK;
        }
    }
    // Unreachable given the low-range check above, but keep the function
    // total rather than falling off the end.
    return CONE_TABLE_ERR_OUT_OF_RANGE_LOW;
}
