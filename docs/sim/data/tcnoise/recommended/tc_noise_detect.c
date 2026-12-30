#include "tc_noise_detect.h"

#include <math.h>

void tc_noise_reset(tc_noise_t *s)
{
    s->prev_c = NAN;
    s->prev_on = s->prev2_on = false;
    s->have = 0u;
    s->n_ev = 0u;
    for (uint8_t i = 0; i < TCN_N_EV; i++) s->ev_s[i] = 0u;
    s->last_step_c = 0.0f;
    /* `latched` is deliberately NOT cleared here: it lasts for the firing (cleared by tc_noise_clear_latch at the next start) */
}

void tc_noise_clear_latch(tc_noise_t *s)
{
    s->latched = false;
    tc_noise_reset(s);
}

float tc_noise_dmin_c(float rate_c_per_s)
{
    const float d = 4.0f * rate_c_per_s * 10.0f;
    return d > TCN_D_MIN_C ? d : TCN_D_MIN_C;
}

bool tc_noise_sample(tc_noise_t *s, float reading_c, bool ok, bool relay_on, uint32_t now_s, float d_min_c)
{
    if (!ok || !isfinite(reading_c)) {
        const bool l = s->latched;
        tc_noise_reset(s);
        s->latched = l;
        return s->latched;
    }
    if (s->have >= 2u && isfinite(s->prev_c)) {
        const float d = reading_c - s->prev_c;
        const bool e_now = relay_on != s->prev_on, e_prev = s->prev_on != s->prev2_on;
        const bool fits = (e_now && ((d > 0.0f) == relay_on)) || (e_prev && d > 0.0f);
        if (fabsf(d) >= d_min_c && fits) {
            s->last_step_c = d;
            if (s->n_ev == TCN_N_EV) {
                for (uint8_t i = 1; i < TCN_N_EV; i++) s->ev_s[i - 1] = s->ev_s[i];
                s->n_ev--;
            }
            s->ev_s[s->n_ev++] = now_s;
            uint8_t inside = 0u;
            for (uint8_t i = 0; i < s->n_ev; i++) if (now_s - s->ev_s[i] <= TCN_WIN_S) inside++;
            if (inside >= TCN_N_EV) s->latched = true;
        }
    }
    s->prev2_on = s->prev_on;
    s->prev_on = relay_on;
    s->prev_c = reading_c;
    if (s->have < 2u) s->have++;
    return s->latched;
}

float tc_noise_slew(float out, float in, float slew_c_per_s, float dt_s)
{
    if (!isfinite(out) || !isfinite(in)) return in;
    const float lim = slew_c_per_s * dt_s;
    const float d = in - out;
    return out + (d > lim ? lim : (d < -lim ? -lim : d));
}
