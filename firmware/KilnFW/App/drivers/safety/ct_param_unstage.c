#include "ct_param_unstage.h"

#include <string.h>

#include "safety_cfg_store.h"

size_t ct_param_unstage(SafetyLinkClass *link, const ct_param_unstage_item_t *items, size_t n)
{
    if (!link || !items) {
        return 0;
    }
    size_t failed = 0;
    for (size_t k = 0; k < n; k++) {
        kilnlink_param_value_t v = items[k].fallback;
        size_t count = safety_cfg_store_param_count();
        for (size_t i = 0; i < count; i++) {
            safety_cfg_param_t row;
            memset(&row, 0, sizeof(row));
            if (!safety_cfg_store_get_by_index(i, &row) || row.param_id != items[k].param_id) {
                continue;
            }
            if (row.set && !(items[k].type == KILNLINK_PARAM_TYPE_U8 && items[k].u8_limit != 0 &&
                             row.value.u8_val >= items[k].u8_limit)) {
                v = row.value;
            }
            break;
        }
        if (safety_link_send_set_param(link, items[k].param_id, items[k].type, v) != ESP_OK) {
            failed++;
        }
    }
    return failed;
}
