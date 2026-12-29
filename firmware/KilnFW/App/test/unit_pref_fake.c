// Host-test stand-in for the three unit_pref.c entry points that user-facing message formatters
// (profile_executor_run.c, autotune_engine*.c, profiles_http.c/profiles_edit_http.c) call at
// request time. Mirrors unit_pref.c's conversion exactly (ABSOLUTE = *9/5+32, RATE = *9/5, C is
// the identity) without linking the NVS/cfg_fs persistence behind the real module. A test picks
// the unit with unit_pref_fake_set(); the default is Celsius so pinned C messages stay unchanged.
#include "unit_pref.h"
#include "../drivers/common/json_escape_ctl.h"

static unit_pref_t s_fake_unit = UNIT_PREF_CELSIUS;

void unit_pref_fake_set(unit_pref_t pref)
{
    s_fake_unit = pref;
    kiln_json_fahrenheit = (pref == UNIT_PREF_FAHRENHEIT);
}

unit_pref_t unit_pref_get(void)
{
    return s_fake_unit;
}

const char *unit_pref_suffix(unit_pref_t pref)
{
    return pref == UNIT_PREF_FAHRENHEIT ? "F" : "C";
}

float unit_pref_convert(float value_c, unit_pref_t pref, unit_pref_kind_t kind)
{
    if (pref != UNIT_PREF_FAHRENHEIT) {
        return value_c;
    }
    if (kind == UNIT_PREF_KIND_RATE) {
        return value_c * 9.0f / 5.0f;
    }
    return value_c * 9.0f / 5.0f + 32.0f;
}
