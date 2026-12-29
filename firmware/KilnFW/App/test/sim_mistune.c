// sim_mistune -- TEST FIXTURE: never shipped; bench values never ship.
// See sim_mistune.h for what this is and why.
#include "sim_mistune.h"
#include <stdio.h>

sim_mistune_factors_t sim_mistune_factors(sim_mistune_level_t level)
{
    switch (level) {
        case SIM_MISTUNE_HOT:
            return (sim_mistune_factors_t){.mismatch_k = 0.5f, .mismatch_tau = 2.0f, .mismatch_l = 0.5f};
        case SIM_MISTUNE_COLD:
            return (sim_mistune_factors_t){.mismatch_k = 2.0f, .mismatch_tau = 0.5f, .mismatch_l = 2.0f};
        case SIM_MISTUNE_SLOW_INTEGRAL:
            return (sim_mistune_factors_t){.mismatch_k = 1.0f, .mismatch_tau = 3.0f, .mismatch_l = 1.0f};
        case SIM_MISTUNE_MATCHED:
        default:
            return (sim_mistune_factors_t){.mismatch_k = 1.0f, .mismatch_tau = 1.0f, .mismatch_l = 1.0f};
    }
}

/* SIMC PID gains for the simulators (moved here from the removed pid_autotune.c, which no shipping code called):
 * Kc = tau / (K * (lambda + L)), Ti = min(tau, 4 * (lambda + L)), Td = L / 2, lambda = 3 L by default
 * (lambda = tau when L = 0 and no lambda is given). Refuses an invalid model or a gain K <= 0. */
autotune_gains_t sim_simc_pid(const fopdt_model_t *model, float lambda_s)
{
    autotune_gains_t g = {.kp = 0.0f, .ki = 0.0f, .kd = 0.0f, .rule = AUTOTUNE_RULE_SIMC, .refusal = AUTOTUNE_REFUSAL_OK};
    if (!model->valid) {
        g.refusal = AUTOTUNE_REFUSAL_INVALID_MODEL;
        snprintf(g.refusal_reason, sizeof(g.refusal_reason), "FOPDT model is invalid: %s", model->invalid_reason);
        return g;
    }
    if (model->k_gain_c_per_duty <= 0.0f) {
        g.refusal = AUTOTUNE_REFUSAL_NONPOSITIVE_GAIN;
        snprintf(g.refusal_reason, sizeof(g.refusal_reason), "fitted plant gain K = %.4f degC/duty is not positive",
                 (double)model->k_gain_c_per_duty);
        return g;
    }
    if (!(model->dead_time_s > 0.0f) && !(lambda_s > 0.0f)) {
        if (!(model->tau_s > 0.0f)) {
            g.refusal = AUTOTUNE_REFUSAL_DEAD_TIME_TOO_SMALL;
            snprintf(g.refusal_reason, sizeof(g.refusal_reason), "SIMC needs a positive dead time; this fit has L = %.3f s",
                     (double)model->dead_time_s);
            return g;
        }
        lambda_s = model->tau_s;
    }
    const float lambda = (lambda_s > 0.0f) ? lambda_s : 3.0f * model->dead_time_s;
    const float kc = model->tau_s / (model->k_gain_c_per_duty * (lambda + model->dead_time_s));
    float ti = model->tau_s;
    const float ti_cap = 4.0f * (lambda + model->dead_time_s);
    if (ti_cap < ti) ti = ti_cap;
    g.kp = kc;
    g.ki = (ti > 0.0f) ? kc / ti : 0.0f;
    g.kd = kc * model->dead_time_s / 2.0f;
    return g;
}

autotune_gains_t sim_mistune_tune(float true_k_c_per_duty, float true_tau_s, float true_l_s,
                                   sim_mistune_level_t level)
{
    sim_mistune_factors_t f = sim_mistune_factors(level);

    fopdt_model_t model = {0};
    model.k_gain_c_per_duty = true_k_c_per_duty * f.mismatch_k;
    model.tau_s = true_tau_s * f.mismatch_tau;
    model.dead_time_s = true_l_s * f.mismatch_l;
    model.valid = true;

    return sim_simc_pid(&model, 0.0f);
}
