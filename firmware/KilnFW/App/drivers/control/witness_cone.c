#include "witness_cone.h"

#include <math.h>
#include <string.h>

#include "cone_table.h"

witness_state_t witness_state_from_f(double f)
{
    if (!(f >= WITNESS_F_STARTING)) return WITNESS_UPRIGHT; // also NaN
    if (f < WITNESS_F_HALF) return WITNESS_STARTING;
    if (f < WITNESS_F_DOWN) return WITNESS_HALF;
    return WITNESS_DOWN;
}

static int bend_in(double f, double lo, double hi)
{
    double b = 1000.0 * (f - lo) / (hi - lo);
    if (b < 0.0) b = 0.0;
    if (b > 1000.0) b = 1000.0;
    return (int)(b + 0.5);
}

int witness_bend_from_f(double f)
{
    switch (witness_state_from_f(f)) {
    case WITNESS_STARTING: return bend_in(f, WITNESS_F_STARTING, WITNESS_F_HALF);
    case WITNESS_HALF: return bend_in(f, WITNESS_F_HALF, WITNESS_F_DOWN);
    case WITNESS_DOWN: {
        double b = 1000.0 * (f - 1.0);
        if (!(b < 1000.0)) b = 1000.0; // also +Inf
        return (int)(b + 0.5);
    }
    default: return 0;
    }
}

double witness_f_at_offset(double f, double s, double dt_c)
{
    if (!(f > 0.0) || !isfinite(f) || !isfinite(s) || !isfinite(dt_c)) return 0.0;
    return f * exp(-dt_c * s / f);
}

void witness_set_states(const double f[WITNESS_SET_CONES], witness_state_t state_out[WITNESS_SET_CONES],
                        int bend_out[WITNESS_SET_CONES])
{
    double prev = 0.0;
    for (int i = 0; i < WITNESS_SET_CONES; i++) {
        double e = (f && f[i] > 0.0) ? f[i] : 0.0;
        if (i > 0 && e > prev) e = prev;
        prev = e;
        if (state_out) state_out[i] = witness_state_from_f(e);
        if (bend_out) bend_out[i] = witness_bend_from_f(e);
    }
}

bool witness_reading_is_hot_start(float first_reading_c)
{
    return isfinite(first_reading_c) && first_reading_c > WITNESS_HOT_START_C;
}

bool witness_firing_cone_valid(int idx)
{
    int lo = -1, hi = -1;
    for (int i = 0; i < cone_table_count(); i++) {
        const char *l = cone_table_get(i)->cone_label;
        if (strcmp(l, WITNESS_FIRING_CONE_MIN_LABEL) == 0) lo = i;
        if (strcmp(l, WITNESS_FIRING_CONE_MAX_LABEL) == 0) hi = i;
    }
    return lo >= 0 && hi >= lo && idx >= lo && idx <= hi;
}
