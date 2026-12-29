// E3e: production bootstrap PI. See autotune_boot_pi.h. Pure: no globals, no I/O, small frames.
#include "autotune_boot_pi.h"

#include <math.h>
#include <string.h>

float boot_pi_start_kp(float max_temp_c)
{
    float span = max_temp_c - 20.0f;
    if (!(span > 1.0f)) span = 1.0f;
    return 1.0f / (0.04f * span);
}

float boot_pi_range_c(float max_temp_c)
{
    float span = max_temp_c - 20.0f;
    if (!(span > 1.0f)) span = 1.0f;
    return 10.0f * span;
}

bool boot_pi_args_ok(float kp_start, float max_temp_c, float ambient_c)
{
    return isfinite(max_temp_c) && isfinite(ambient_c) && max_temp_c > ambient_c + 1.0f && isfinite(kp_start) && kp_start > 0.0f;
}

bool boot_pi_init(boot_pi_t *p, float kp_start, float max_temp_c, float ambient_c)
{
    memset(p, 0, sizeof(*p));
    p->ti = BOOT_PI_TI_S;
    // Fail closed: a state that never accumulates and commands no heat.
    if (!boot_pi_args_ok(kp_start, max_temp_c, ambient_c)) {
        p->refused = true;
        return false;
    }
    p->kp_start = kp_start;
    p->kp = kp_start;
    boot_pi_resp_init(&p->resp);
    return true;
}

float boot_pi_expected_rate_cpm(float power_w, float volume_dl)
{
    if (!isfinite(power_w) || !isfinite(volume_dl) || !(power_w > 0.0f) || !(volume_dl > 0.0f)) return 0.0f;
    return BOOT_PI_FH_K_CPM_L_PER_KW * (power_w / 1000.0f) / (volume_dl / 10.0f);
}

void boot_pi_set_expected_rate(boot_pi_t *p, float rate_cpm)
{
    p->fh_budget_s = 0.0f;
    if (isfinite(rate_cpm) && rate_cpm > BOOT_PI_FH_GATE_CPM) p->fh_budget_s = fmaxf(1.0f, BOOT_PI_FH_RISE_C / (rate_cpm / 60.0f));
}

// New gains from k'; true when they differ from the current ones by 5% or more.
static bool boot_pi_gains(boot_pi_t *p)
{
    float target = p->kp_start;
    if (p->k_est > 0.0f) target = 1.0f / (p->k_est * BOOT_PI_HORIZON_S);
    if (target > p->kp_start) target = p->kp_start;
    if (target < p->kp_start / BOOT_PI_KP_FLOOR_DIV) target = p->kp_start / BOOT_PI_KP_FLOOR_DIV;
    if (target > p->kp * BOOT_PI_UP_STEP) target = p->kp * BOOT_PI_UP_STEP;
    float ti = BOOT_PI_TI_S;
    if (p->k_est > 0.0f) {
        float s = BOOT_PI_TI_REF_K / p->k_est;
        if (s > 1.0f) s = 1.0f;
        ti = BOOT_PI_TI_S * s;
        if (ti < BOOT_PI_TI_FLOOR_S) ti = BOOT_PI_TI_FLOOR_S;
    }
    if (fabsf(target / p->kp - 1.0f) < 0.05f && fabsf(ti / p->ti - 1.0f) < 0.05f) return false;
    p->kp = target;
    p->ti = ti;
    return true;
}

// Close the open block; returns BOOT_PI_R_* bits.
static unsigned boot_pi_close(boot_pi_t *p, float ambient_c)
{
    const uint32_t j = p->nb % BOOT_PI_RING;
    const bool sat = (p->acc_du / p->acc_n) >= BOOT_PI_SAT_DUTY;
    unsigned ret = BOOT_PI_R_BLOCK | (sat ? BOOT_PI_R_SAT : 0u);
    p->m[j] = (float)(p->acc_q / p->acc_n);
    p->u[j] = (float)(p->acc_u / p->acc_n);
    if (p->acc_bad || sat) p->bad_mask |= (uint8_t)(1u << j); else p->bad_mask &= (uint8_t)~(1u << j);
    p->acc_q = p->acc_u = p->acc_du = 0.0;
    p->acc_n = 0;
    p->acc_bad = false;
    p->nb++;
    if (p->done) return ret;

    if (p->nb > BOOT_PI_WIN_BLOCKS) {
        const uint32_t jo = (j + 1u) % BOOT_PI_RING; // the block WIN_BLOCKS earlier
        const float r = (p->m[j] - p->m[jo]) / (BOOT_PI_WIN_BLOCKS * BOOT_PI_BLOCK_S);
        float ubar = 0.0f;
        for (uint32_t k = 0; k < BOOT_PI_WIN_BLOCKS; k++) ubar += p->u[(j + BOOT_PI_RING - k) % BOOT_PI_RING];
        ubar /= (float)BOOT_PI_WIN_BLOCKS;
        if (p->bad_mask == 0 && ubar > BOOT_PI_MIN_UBAR && p->m[j] - ambient_c < BOOT_PI_K_DONE_C) {
            p->o_ruu += (double)ubar * ubar;
            p->o_ru += (double)ubar * r;
            p->o_n++;
        }
    }
    if ((p->nb % BOOT_PI_WIN_BLOCKS) == 0) {
        const float k_before = p->k_est;
        if (p->o_n >= 4 && p->o_ruu > 0.0) {
            float k = (float)(p->o_ru / p->o_ruu);
            if (isfinite(k) && k > 1.0e-4f) p->k_est = k;
        }
        if (p->m[j] - ambient_c >= BOOT_PI_K_DONE_C && p->k_est > 0.0f) p->done = true;
        if (p->k_est != k_before && boot_pi_gains(p)) ret |= BOOT_PI_R_GAINS;
    }
    return ret;
}

void boot_pi_resp_init(boot_pi_resp_t *r)
{
    memset(r, 0, sizeof(*r));
    r->t_on_s = -1.0f;
    r->q_on = NAN;
}

void boot_pi_resp_tick(boot_pi_resp_t *r, float q, bool relay_on, float dt_s)
{
    r->t_s += dt_s; // the clock runs through bad readings: a dropout must not shorten l_meas
    if (!isfinite(q)) return; // a NaN reading must not poison q_on / l_meas
    if (relay_on && r->t_on_s < 0.0f) { r->t_on_s = r->t_s; r->q_on = q; } // only this zone's own relay starts the clock
    if (r->t_on_s >= 0.0f && r->l_meas_s <= 0.0f && q - r->q_on >= BOOT_PI_RESP_RISE_C) r->l_meas_s = r->t_s - r->t_on_s;
}

unsigned boot_pi_tick(boot_pi_t *p, float q, bool relay_on, float duty, bool bad, float dt_s, float ambient_c)
{
    if (p->refused) return 0u;
    if (relay_on && p->k_est <= 0.0f) p->fh_on_s += dt_s;
    if (p->fh_budget_s > 0.0f && !p->fh_ended && isfinite(q)) { // first-heat limit: arm on a cold first reading, end on a 1 C rise from the running minimum
        if (!p->fh_decided) {
            p->fh_decided = true;
            p->fh_armed = q <= ambient_c + BOOT_PI_FH_COLD_REL_C;
            p->fh_min_q = q;
        } else if (p->fh_armed) {
            if (q < p->fh_min_q) p->fh_min_q = q;
            else if (q - p->fh_min_q >= BOOT_PI_RESP_RISE_C) p->fh_ended = true;
        }
    }
    boot_pi_resp_tick(&p->resp, q, relay_on, dt_s); // measurement first: its clock also runs on a NaN-duty tick (as the legacy sim path does)
    // A non-finite reading or duty would poison the sums (and k' for good): taint the open block and skip the tick.
    if (!isfinite(q) || !isfinite(duty)) {
        p->acc_bad = true;
        return 0u;
    }
    p->acc_q += q;
    p->acc_u += relay_on ? 1.0 : 0.0;
    p->acc_du += duty;
    p->acc_n++;
    if (bad) p->acc_bad = true;
    if ((float)p->acc_n * dt_s >= BOOT_PI_BLOCK_S) return boot_pi_close(p, ambient_c);
    return 0u;
}

// The first-heat limit is in force: armed on a cold start, no 1 C rise yet, no k', and the first pulse has started the clock.
static bool boot_pi_fh_live(const boot_pi_t *p)
{
    return p->fh_budget_s > 0.0f && (p->fh_armed || !p->fh_decided) && !p->fh_ended && p->k_est <= 0.0f;
}
static bool boot_pi_fh_active(const boot_pi_t *p) { return boot_pi_fh_live(p) && p->resp.t_on_s >= 0.0f; }

// Relay-on seconds allowed so far: one budget per elapsed round. (int) truncation = floor for a non-negative argument (no floorf: the executor stack has no room).
static float boot_pi_fh_allowed_s(const boot_pi_t *p)
{
    if (p->resp.t_on_s < 0.0f) return p->fh_budget_s; // before the first pulse: the first round's allowance
    return p->fh_budget_s * (1.0f + (float)(int)((p->resp.t_s - p->resp.t_on_s) / BOOT_PI_FH_ROUND_S));
}

bool boot_pi_set_heater(boot_pi_t *p, uint32_t window_ms, uint32_t min_on_ms, uint32_t min_off_ms)
{
    if (window_ms == 0u) return false;
    const uint32_t mo = (min_on_ms < 10000u) ? 10000u : min_on_ms; // heater_output.c: HEATER_MIN_ON_MS_FLOOR
    const uint32_t on_ms = mo + 1u; // one ms over, so the float truncation of duty x window still reaches the minimum
    if (on_ms >= window_ms || window_ms - on_ms < min_off_ms) return false;
    const float need = (float)on_ms / (float)window_ms;
    p->render_floor = need;
    return true;
}

float boot_pi_cap_duty(const boot_pi_t *p, float duty)
{
    if (p->refused) return 0.0f;
    if (boot_pi_fh_active(p) && p->fh_on_s >= boot_pi_fh_allowed_s(p)) return 0.0f;
    const float cap = (p->render_floor > BOOT_PI_COLD_CAP) ? p->render_floor : BOOT_PI_COLD_CAP;
    if (p->k_est <= 0.0f && !(duty <= cap)) return cap; // NaN caps too
    return duty;
}

float boot_pi_window_cap(const boot_pi_t *p, float duty, float window_s, float min_on_s)
{
    if (p->refused || !boot_pi_fh_live(p) || !(window_s > 0.0f)) return duty; // the first pulse is capped too (a 600 s window would otherwise latch ~100 s)
    const float left = boot_pi_fh_allowed_s(p) - p->fh_on_s;
    if (!(left > 0.0f)) return 0.0f;
    float cap = left / window_s;
    if (cap * window_s < min_on_s + 0.001f) cap = (min_on_s + 0.001f) / window_s; // one ms over the minimum on-time (as boot_pi_set_heater): the float truncation of duty x window must not land under it (ATWIN review 1)
    return (duty < cap) ? duty : cap;
}

float boot_pi_unwind(const boot_pi_t *p, float rate_c_per_s, float ki)
{
    if (!(p->k_est > 0.0f) || !(ki > 0.0f)) return 0.0f;
    return BOOT_PI_UNWIND_FRAC * (fabsf(rate_c_per_s) / p->k_est) / ki;
}
