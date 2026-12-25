#include <stdio.h>
#include <math.h>
#include <string.h>
#include "thermal_guard.h"
/* flat noisy reading 25 C under the setpoint; the PID duty ramps from d0 by slope per second up to 1.0; the executor commands 1.0 while the probe is set.
 * returns the trip second; *eq = full-power-equivalent seconds commanded up to the trip */
static double run(float d0, float slope, float hold, float win, double *eq, int *pr)
{
    thermal_guard_cfg_t c; memset(&c, 0, sizeof c); c.max_temp_c = 1300; c.min_temp_c = -20; c.sanity_rate_c_per_min = 0.5f; c.climb_window_floor_s = win;
    thermal_guard_state_t s; memset(&s, 0, sizeof s); thermal_guard_reset(&s); *eq = 0; *pr = 0;
    thermal_guard_input_t in; memset(&in, 0, sizeof in); in.sensor_ok = true; in.dt_s = 1; in.setpoint_c = 725; in.duty_rail = 1; in.g1_probe_ok = true; in.model_hold_duty = hold;
    for (int t = 1; t < 20000; t++) {
        float d = d0 + slope * t; if (d > 1) d = 1;
        bool was = s.g1_probe; in.commanded_duty = was ? 1.0f : d; *eq += in.commanded_duty;
        in.measurement_c = 700.0f + ((t & 1) ? 0.15f : -0.15f);
        if (thermal_guard_tick(&s, &c, &in)) return t;
        if (s.g1_probe && !was) (*pr)++;
    }
    return -1;
}
int main(void)
{
    double bd = -1e9; float a = 0, b = 0; double be = 0; int n = 0, later = 0;
    for (float d0 = 0.30f; d0 <= 0.86f; d0 += 0.01f) for (float sl = 0; sl <= 0.0012f; sl += 0.00002f) {
        double e0, e1; int p0, p1; double t0 = run(d0, sl, 0.0f, 900, &e0, &p0), t1 = run(d0, sl, 0.35f, 900, &e1, &p1);
        if (t0 < 0 || t1 < 0) continue;
        n++; if (t1 > t0 + 1) later++;
        if (t1 - t0 > bd) { bd = t1 - t0; a = d0; b = sl; be = e1 - e0; }
    }
    printf("cases %d, later than without the probe %d, worst %.0f s later (d0 %.2f slope %.5f/s), extra full-power seconds %.0f; sizeof state %u input %u\n", n, later, bd, a, b, be, (unsigned)sizeof(thermal_guard_state_t), (unsigned)sizeof(thermal_guard_input_t));
    return 0;
}
