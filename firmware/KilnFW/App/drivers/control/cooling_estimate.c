#include "cooling_estimate.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define COOL_DEFAULT_C 0.2f
#define COOL_SHAPE_WINDOW 360u /* newest samples used for the shape (6 h) */
#define COOL_MIN_RATE_C_H 0.5f
#define COOL_STEP_MIN 2.0f
#define COOL_DEFAULT_K_PER_H 0.2f
#define COOL_MODEL_E_REF 500.0f
#define COOL_REF_VOLUME_L 200.0f

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static size_t ring_n(const cooling_est_t *e)
{
    return e->total < COOLING_RING_SAMPLES ? (size_t)e->total : (size_t)COOLING_RING_SAMPLES;
}

/* i = 0 is the oldest kept sample. */
static float ring_at(const cooling_est_t *e, size_t i)
{
    const size_t n = ring_n(e);
    const uint32_t idx = (uint32_t)((e->total - n + i) % COOLING_RING_SAMPLES);
    return (float)e->dc[idx] / 10.0f;
}

static void series_reset(cooling_est_t *e)
{
    e->total = 0;
    e->was_hot = false;
    e->peak_c = 0.0f;
    e->model_ready = false;
}

void cooling_est_reset(cooling_est_t *e)
{
    memset(e, 0, sizeof(*e));
}

/* Least-squares slope of y over x = 0..n-1 (per sample); mean_out gets the mean. */
static float line_slope(const float *y, size_t n, float *mean_out)
{
    float sy = 0.0f;
    for (size_t i = 0; i < n; i++) sy += y[i];
    const float my = sy / (float)n;
    const float mx = (float)(n - 1) / 2.0f;
    float sxy = 0.0f, sxx = 0.0f;
    for (size_t i = 0; i < n; i++) {
        const float dx = (float)i - mx;
        sxy += dx * (y[i] - my);
        sxx += dx * dx;
    }
    if (mean_out) *mean_out = my;
    return sxx > 0.0f ? sxy / sxx : 0.0f;
}

/* Fit k = a + b * E (per MINUTE) on the 20-minute rates of the newest m samples. Needs 6 pairs and an E spread of min_range_c. */
static bool fit_ab(const cooling_est_t *e, size_t m_max, float amb, float min_range_c, float *a_out, float *b_out, float *range_out)
{
    const size_t n = ring_n(e);
    const size_t m = n < m_max ? n : m_max;
    if (m < 40u) return false;
    const size_t base = n - m;
    float sx = 0, sy = 0, sxx = 0, sxy = 0, xmin = 1e9f, xmax = -1e9f;
    int cnt = 0;
    for (size_t i = 10; i + 10 < m; i += 5) {
        const float e_i = ring_at(e, base + i) - amb;
        if (e_i < 5.0f) continue;
        const float r = -(ring_at(e, base + i + 10) - ring_at(e, base + i - 10)) / 20.0f;
        const float y = r / e_i;
        sx += e_i; sy += y; sxx += e_i * e_i; sxy += e_i * y;
        if (e_i < xmin) xmin = e_i;
        if (e_i > xmax) xmax = e_i;
        cnt++;
    }
    if (cnt < 6) return false;
    if (range_out) *range_out = xmax - xmin;
    if (xmax - xmin < min_range_c) return false;
    const float den = (float)cnt * sxx - sx * sx;
    if (!(den > 1e-6f)) return false;
    const float b = ((float)cnt * sxy - sx * sy) / den;
    const float a = (sy - b * sx) / (float)cnt;
    *a_out = a;
    *b_out = b;
    return true;
}

static void series_reset_keep_prev(cooling_est_t *e)
{
    series_reset(e);
    e->blocked = true;
    e->clean = 0;
}

/* State 3 has to be EARNED (the one rule, see cooling_estimate.h): every sensor that counts has its chain bit (seen hot in a run, believed, unflagged,
 * followed down with no loss of COOLING_GAP_S), or, as the only other way, two or more valid readings that agree. */
static bool cooling_witnessed(const cooling_est_t *e)
{
    const bool earned = e->counts != 0u && (e->chain & e->counts) == e->counts;
    return earned || (e->n_read >= 2u && e->agree);
}

/* Reference excess R of one sensor slot (zone 0..7, J7 = slot 8): R = max(R * exp(-COOLING_REF_K_PER_H * dt), reading - ambient), fed on every
 * sample that has a reading, also during a run, never cleared at a run start, a gap, a lost sensor or a change of the set of valid sensors. A reading
 * whose excess is under COOLING_REF_FRAC * R while R > COOLING_REF_MIN_C is not a kiln (flag), see cooling_estimate.h. */
static void refs_update(cooling_est_t *e, const cooling_in_t *in, bool run_active, float amb, float safe_c, uint32_t now_s)
{
    float dt = 0.0f;
    if (e->ref_t) dt = (float)(uint32_t)(now_s - e->ref_s);
    if (dt > 7.0f * 86400.0f) dt = 7.0f * 86400.0f;
    e->ref_s = now_s;
    e->ref_t = true;
    const float dref = expf(-COOLING_REF_K_PER_H * dt / 3600.0f), dslow = expf(-COOLING_SLOW_K_PER_H * dt / 3600.0f);
    for (unsigned i = 0; i < COOLING_SLOTS; i++) {
        e->ref_c[i] *= dref;
        e->slow_c[i] *= dslow;
    }
    if (in == NULL) return;
    for (unsigned i = 0; i < COOLING_SLOTS; i++) {
        float c;
        if (i < COOLING_MAX_ZONES) {
            if ((in->zone_mask & (1u << i)) == 0u || !isfinite(in->zone_c[i])) continue;
            c = in->zone_c[i];
        } else {
            if (!in->j7_ok || !isfinite(in->j7_c)) continue;
            c = in->j7_c;
        }
        const float ex = fmaxf(clampf(c, -300.0f, 3200.0f) - amb, 0.0f);
        const uint16_t bit = (uint16_t)(1u << i);
        /* H2: a sensor with no valid reading for COOLING_GAP_S or more has lost its chain. */
        if ((e->seen_mask & bit) != 0u && (uint32_t)(now_s - e->seen_s[i]) >= COOLING_GAP_S) e->chain &= (uint16_t)~bit;
        e->seen_mask |= bit;
        e->seen_s[i] = now_s;
        if ((e->flag_mask & bit) == 0u) {
            /* M1: only while R is above both COOLING_REF_MIN_C and the limit's excess: below that the last believed reading was already under the limit. */
            if (e->ref_c[i] > fmaxf(COOLING_REF_MIN_C, safe_c - amb) && ex < COOLING_REF_FRAC * e->ref_c[i]) {
                e->flag_mask |= bit;
                e->flag_s[i] = now_s;
            }
        } else if (ex >= COOLING_CLEAR_FRAC * e->slow_c[i] ||
                   (e->slow_c[i] + amb < safe_c && (uint32_t)(now_s - e->flag_s[i]) >= COOLING_FLAG_MIN_S)) { /* H4: the envelope not before 12 h */
            e->flag_mask &= (uint16_t)~bit;
        }
        if (c >= safe_c) e->hot_mask |= bit; else e->hot_mask &= (uint16_t)~bit;
        /* A flagged sensor loses its chain; an unflagged one that reads the limit or more in a run this estimator watched is seen, believed and unflagged. */
        if ((e->flag_mask & bit) != 0u) e->chain &= (uint16_t)~bit;
        /* M1: a reading far under this sensor's own reference during a run is not a kiln (a fallen-out thermocouple in a hold near the limit never
         * reaches the flag's R gate): the chain is dropped without a flag, so state 3 is not earned from it. */
        else if (run_active && ex < COOLING_REF_FRAC * e->ref_c[i]) e->chain &= (uint16_t)~bit;
        else if (run_active && c >= safe_c) e->chain |= bit;
        if (ex > e->ref_c[i]) e->ref_c[i] = ex;
        if (ex > e->slow_c[i]) e->slow_c[i] = ex;
    }
}

void cooling_est_sample_in(cooling_est_t *e, bool run_active, const cooling_in_t *in, bool relay_on, float safe_c, float ambient_c,
                           uint32_t now_s)
{
    const float amb = clampf(ambient_c, 5.0f, 45.0f);
    if (in != NULL) {
        /* A changed zone configuration (zones with a thermocouple, or which thermocouples) breaks every chain. */
        if (e->cfg_have && (e->expect != in->zone_expect || e->cfg_sig != in->cfg_sig)) e->chain = 0;
        e->cfg_have = true;
        e->cfg_sig = in->cfg_sig;
    }
    if (run_active && !e->run_prev) {
        e->chain &= e->hot_mask; /* H1: a run that begins with a sensor already low does not keep that sensor's chain */
        e->low_since_s = 0;
        /* A new start: the flags of the sensors are NOT cleared (R and the flags live through a run: a thermocouple that fell out in the firing is
         * still flagged when the run ends). */
        e->latched = false;
        e->safe_since_s = 0;
        e->miss = false;
        e->safe_on = false;
        e->below_n = 0;
        e->rise_pend = false;
        e->j7_hot_last = false;
    }
    if (!run_active && e->run_prev) {
        e->latched = true;
        e->safe_since_s = 0;
        e->safe_on = false;
        e->below_n = 0;
    }
    e->run_prev = run_active;
    if (in != NULL) e->expect = in->zone_expect;
    e->j7_usable = in != NULL && in->j7_ok;

    /* The readings: the hottest of every valid zone and of J7 when usable (also during a run: they feed the references). */
    uint16_t mask = 0;
    float hottest_c = 0.0f;
    bool valid = false, j7_top = false;
    float min_ex = 1e9f, max_ex = -1e9f;
    unsigned n_read = 0;
    if (in != NULL) {
        for (unsigned z = 0; z < COOLING_MAX_ZONES; z++) {
            if ((in->zone_mask & (1u << z)) == 0u || !isfinite(in->zone_c[z])) continue;
            mask |= (uint16_t)(1u << z);
            if (!valid || in->zone_c[z] > hottest_c) { hottest_c = in->zone_c[z]; j7_top = false; }
            valid = true;
            n_read++;
            const float ex = fmaxf(in->zone_c[z] - amb, 0.0f);
            if (ex < min_ex) min_ex = ex;
            if (ex > max_ex) max_ex = ex;
        }
        if (in->j7_ok && isfinite(in->j7_c)) {
            mask |= COOLING_J7_BIT;
            if (!valid || in->j7_c > hottest_c) { hottest_c = in->j7_c; j7_top = true; }
            valid = true;
            n_read++;
            const float ex = fmaxf(in->j7_c - amb, 0.0f);
            if (ex < min_ex) min_ex = ex;
            if (ex > max_ex) max_ex = ex;
        }
    }
    const uint16_t zmask = (uint16_t)(mask & 0xFFu);
    refs_update(e, in, run_active, amb, safe_c, now_s);
    e->counts = (uint16_t)((uint16_t)e->expect | (e->j7_usable ? COOLING_J7_BIT : 0u));
    /* Flag 1: any sensor that counts (an expected zone, J7 while usable) is flagged. A new flag restarts the series. */
    const bool fall_now = (e->flag_mask & e->counts) != 0u;
    const bool fall_new = fall_now && !e->fall_flag;
    e->fall_flag = fall_now;

    if (run_active) {
        series_reset(e);
        e->blocked = true;
        e->clean = 0;
        e->hard_block = true;
        return;
    }
    if (valid) {
        e->n_read = (uint8_t)(n_read > 255u ? 255u : n_read);
        e->agree = n_read >= 2u && (min_ex >= COOLING_AGREE_FRAC * max_ex || max_ex - min_ex <= COOLING_AGREE_C);
        if (e->j7_usable) e->j7_hot_last = j7_top; /* J7 gone: the last answer stays (L5) */
    }
    /* Flag 2: a configured zone (a thermocouple in zones_config) without a valid reading, or J7 lost when it was the hottest reading. Also while nothing
     * at all is valid, or a relay is on. */
    e->miss = e->latched && (((uint16_t)e->expect & (uint16_t)~zmask) != 0u || (e->j7_hot_last && !e->j7_usable));
    if (fall_new) {
        series_reset_keep_prev(e);
        e->rise_pend = false;
    }

    if (relay_on || !valid || !isfinite(hottest_c)) {
        series_reset(e);
        e->blocked = true;
        e->clean = 0;
        e->hard_block = true;
        if (valid && isfinite(hottest_c)) e->last_hot_c = clampf(hottest_c, -300.0f, 3200.0f);
        return;
    }

    const float t = clampf(hottest_c, -300.0f, 3200.0f);
    e->last_hot_c = t;
    e->hard_block = false;

    /* H2: a change of the set of valid sensors starts a new series (the step from one sensor to another is not cooling). Nothing else is cleared. */
    const bool mask_changed = e->total > 0u && mask != e->prev_mask;
    e->prev_mask = mask;
    if (mask_changed) {
        series_reset_keep_prev(e);
        e->rise_pend = false;
    }
    if (e->total >= 1u) {
        const size_t n = ring_n(e);
        const size_t look = n < COOLING_RISE_LOOKBACK ? n : COOLING_RISE_LOOKBACK;
        float lo = 1e9f;
        for (size_t i = n - look; i < n; i++) {
            const float v = ring_at(e, i);
            if (v < lo) lo = v;
        }
        if (t > lo + COOLING_RISE_C) {
            /* L3: one sample above the limit is noise; two in a row are a rise. */
            if (e->rise_pend) {
                series_reset_keep_prev(e);
                e->rise_pend = false;
            } else {
                e->rise_pend = true;
            }
        } else {
            e->rise_pend = false;
        }
    }
    if (e->total == 0u) {
        e->was_hot = t >= safe_c;
        e->peak_c = t;
    }
    e->dc[e->total % COOLING_RING_SAMPLES] = (int16_t)lroundf(t * 10.0f);
    e->total++;
    if (t > e->peak_c) e->peak_c = t;
    if (e->blocked && ++e->clean >= 3u) e->blocked = false;

    /* A cooldown seen with no run in this boot (restart): show the banner too. L4: a slow kiln (small excess, low k) falls under 3 C in
     * 15 minutes, so a fall of 3 C over 45 minutes counts as well. */
    if (!e->latched && !e->blocked && e->total >= 15u && t > safe_c + 10.0f) {
        const size_t n = ring_n(e);
        if (ring_at(e, n - 15u) - t >= 3.0f || (n >= 45u && ring_at(e, n - 45u) - t >= 3.0f)) e->latched = true;
    }

    /* "Safe": 3 samples in a row below the limit, released only 2 C above it. */
    if (t < safe_c) {
        if (e->below_n < 255u) e->below_n++;
        if (e->below_n >= COOLING_SAFE_SAMPLES) e->safe_on = true;
    } else if (!e->safe_on || t >= safe_c + COOLING_SAFE_BAND_C) {
        e->below_n = 0;
        e->safe_on = false;
    }
    if (e->latched && e->safe_on && !e->fall_flag && !e->miss && cooling_witnessed(e)) {
        if (e->safe_since_s == 0u) {
            e->safe_since_s = now_s | 1u;
            /* One complete cooldown: keep this kiln's numbers. */
            if (e->was_hot && e->total >= 120u && !e->blocked) {
                float a, b, range;
                if (fit_ab(e, COOLING_RING_SAMPLES, ambient_c, 150.0f, &a, &b, &range) && a > 0.0f) {
                    e->model.a_per_h = a * 60.0f;
                    e->model.b_per_h_c = b * 60.0f;
                    e->model.src = COOLING_SRC_MEASURED;
                    e->model_ready = cooling_model_valid(&e->model);
                }
            }
        } else if ((uint32_t)(now_s - (e->safe_since_s & ~1u)) > COOLING_SAFE_HOLD_S) {
            e->latched = false;
        }
    }
    /* L1: a banner that is not state 3 (a dead zone thermocouple, a flag, no witness) ends when the working sensors have been below the limit for 48 h. */
    if (e->latched && e->safe_on) {
        if (e->low_since_s == 0u) e->low_since_s = now_s | 1u;
        else if ((uint32_t)(now_s - (e->low_since_s & ~1u)) > COOLING_LOW_HOLD_S) e->latched = false;
    } else {
        e->low_since_s = 0;
    }
}

void cooling_est_sample(cooling_est_t *e, bool run_active, bool valid, float hottest_c, bool relay_on, float safe_c,
                        float ambient_c, uint32_t now_s)
{
    cooling_in_t in;
    memset(&in, 0, sizeof(in));
    if (valid) {
        in.zone_mask = 1u;
        in.zone_c[0] = hottest_c;
    }
    in.zone_expect = 1u;
    cooling_est_sample_in(e, run_active, &in, relay_on, safe_c, ambient_c, now_s);
}

void cooling_est_get(const cooling_est_t *e, float safe_c, float ambient_c, const cooling_model_t *prior, cooling_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->state = COOLING_NONE;
    out->safe_c = safe_c;
    out->hot_c = e->last_hot_c;
    const float amb = clampf(ambient_c, 5.0f, 45.0f);
    const size_t n = ring_n(e);
    const bool unwitnessed = e->latched && e->safe_on && !cooling_witnessed(e);
    if (e->latched) out->sensor = (e->fall_flag || (unwitnessed && e->n_read >= 2u)) ? 1u : (e->miss ? 2u : 0u);
    if (!e->latched || n == 0u) return;
    const float last = ring_at(e, n - 1u);
    if (e->blocked) {
        /* A series restart after a sensor event still says so (text); a relay, a run or no reading says nothing. */
        if (out->sensor != 0u && !e->hard_block) {
            out->state = COOLING_MEASURING;
            out->hot_c = last;
        }
        return;
    }
    out->hot_c = last;
    /* L5: a hot reading that does not move at all (0.2 C in 30 minutes) is a stuck sensor, not a kiln. */
    if (out->sensor == 0u && n >= 45u && last > safe_c + 10.0f) {
        float lo = 1e9f, hi = -1e9f;
        for (size_t i = n - 30u; i < n; i++) {
            const float v = ring_at(e, i);
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        if (hi - lo <= 0.2f) out->sensor = 1u;
    }
    if (out->sensor == 0u && unwitnessed && e->n_read < 2u) return; /* a restart, one reading, below the limit: no banner at all (never "below") */
    if (out->sensor == 0u && e->safe_on && last < safe_c + COOLING_SAFE_BAND_C) {
        out->state = COOLING_SAFE;
        return;
    }
    if (out->sensor != 0u) {
        out->state = COOLING_MEASURING; /* never SAFE, never a time, while a sensor is in doubt */
        return;
    }
    out->state = COOLING_MEASURING;
    if (n < COOLING_MIN_SAMPLES) return;

    float y[COOLING_RATE_WINDOW];
    const size_t w = n < COOLING_RATE_WINDOW ? n : COOLING_RATE_WINDOW;
    for (size_t i = 0; i < w; i++) y[i] = ring_at(e, n - w + i);
    float mean = 0.0f;
    const float slope = line_slope(y, w, &mean); /* C per minute */
    const float rate_h = -slope * 60.0f;
    if (!(rate_h >= COOL_MIN_RATE_C_H)) return;
    out->rate_valid = true;
    out->state = COOLING_COOLING;
    out->rate_c_per_h = rate_h;

    const float e_mean = fmaxf(mean - amb, 1.0f);
    const float k_now = -slope / e_mean; /* per minute at e_mean */
    float c = COOL_DEFAULT_C;
    if (prior != NULL && cooling_model_valid(prior)) {
        const float kn = prior->a_per_h + prior->b_per_h_c * e_mean;
        if (kn > 0.0f) c = clampf(prior->b_per_h_c * e_mean / kn, 0.0f, 0.5f);
    }
    {
        float a, b, range;
        if (n >= 60u && fit_ab(e, COOL_SHAPE_WINDOW, amb, 0.15f * e_mean, &a, &b, &range)) {
            const float kn = a + b * e_mean;
            if (kn > 0.0f) c = clampf(b * e_mean / kn, 0.0f, 0.5f);
        }
    }
    /* Start from the fitted line's value at the last sample (less noise than the sample itself). */
    const float t_now = mean + slope * ((float)(w - 1u) / 2.0f);
    float e_cur = t_now - amb;
    const float e_thr = safe_c - amb;
    float minutes = 0.0f;
    const float max_min = (float)COOLING_ETA_MAX_S / 60.0f;
    bool done = false;
    while (minutes <= max_min) {
        if (e_cur <= e_thr) { done = true; break; }
        const float k = k_now * (1.0f - c + c * e_cur / e_mean);
        if (!(k > 0.0f)) break;
        e_cur -= k * e_cur * COOL_STEP_MIN;
        minutes += COOL_STEP_MIN;
    }
    if (!done) return;
    out->eta_valid = true;
    out->eta_s = cooling_round_eta_s((uint32_t)(minutes * 60.0f));
}

bool cooling_est_take_model(cooling_est_t *e, cooling_model_t *out)
{
    if (!e->model_ready) return false;
    *out = e->model;
    e->model_ready = false;
    return true;
}

bool cooling_model_valid(const cooling_model_t *m)
{
    if (m == NULL) return false;
    if (!isfinite(m->a_per_h) || !isfinite(m->b_per_h_c)) return false;
    /* k over the whole range 0..1300 C of excess must stay positive and sane (one time constant of 40 min .. 60 h). */
    const float k0 = m->a_per_h;
    const float k1 = m->a_per_h + m->b_per_h_c * 1300.0f;
    return k0 >= 0.016f && k0 <= 1.5f && k1 >= 0.016f && k1 <= 1.5f;
}

uint32_t cooling_model_duration_s(const cooling_model_t *m, float from_c, float to_c, float ambient_c)
{
    if (!cooling_model_valid(m)) return 0;
    const float amb = clampf(ambient_c, 5.0f, 45.0f);
    float e = from_c - amb;
    const float e_thr = to_c - amb;
    float minutes = 0.0f;
    const float max_min = (float)COOLING_ETA_MAX_S / 60.0f;
    while (e > e_thr && minutes < max_min) {
        const float k_min = (m->a_per_h + m->b_per_h_c * e) / 60.0f;
        if (!(k_min > 0.0f)) return COOLING_ETA_MAX_S;
        e -= k_min * e * COOL_STEP_MIN;
        minutes += COOL_STEP_MIN;
    }
    const float s = minutes * 60.0f;
    return s >= (float)COOLING_ETA_MAX_S ? COOLING_ETA_MAX_S : (uint32_t)s;
}

void cooling_model_default(cooling_model_t *out)
{
    const float c = COOL_DEFAULT_C;
    out->a_per_h = COOL_DEFAULT_K_PER_H * (1.0f - c);
    out->b_per_h_c = COOL_DEFAULT_K_PER_H * c / COOL_MODEL_E_REF;
    out->src = COOLING_SRC_DEFAULT;
}

/* Kiln size rule (used only when there is neither a measured cooldown nor a heating model): geometrically similar kilns with the same
 * wall thickness hold heat in proportion to the volume and lose it through the surface, so the cooling rate goes with V^(-1/3). The
 * reference is the owner's measured kiln (about 200 L, k = 0.2 per hour at 500 C of excess); the factor is kept within 0.6 .. 1.5 so a
 * wrong entered volume cannot move the estimate more than that. A constant would be wrong by +-26 percent at 100 L / 400 L. */
void cooling_model_default_for_volume(float volume_l, cooling_model_t *out)
{
    cooling_model_default(out);
    if (!(volume_l >= 1.0f) || !isfinite(volume_l)) return;
    const float f = clampf(cbrtf(COOL_REF_VOLUME_L / volume_l), 0.6f, 1.5f);
    out->a_per_h *= f;
    out->b_per_h_c *= f;
}

void cooling_model_from_tau(float tau_s, cooling_model_t *out)
{
    if (!(tau_s > 0.0f) || !isfinite(tau_s)) {
        cooling_model_default(out);
        return;
    }
    const float k = clampf(3600.0f / tau_s, 0.04f, 1.2f);
    const float c = COOL_DEFAULT_C;
    out->a_per_h = k * (1.0f - c);
    out->b_per_h_c = k * c / COOL_MODEL_E_REF;
    out->src = COOLING_SRC_MODEL;
}

uint32_t cooling_round_eta_s(uint32_t eta_s)
{
    if (eta_s < 600u) {
        uint32_t m = (eta_s + 30u) / 60u;
        return (m < 1u ? 1u : m) * 60u;
    }
    if (eta_s < 3600u) return ((eta_s + 150u) / 300u) * 300u;
    return ((eta_s + 300u) / 600u) * 600u;
}

bool cooling_hottest(const float *temp_c, const bool *ok, size_t n, float *out_c)
{
    bool have = false;
    float best = 0.0f;
    for (size_t i = 0; i < n; i++) {
        if (!ok[i] || !isfinite(temp_c[i])) continue;
        if (!have || temp_c[i] > best) {
            best = temp_c[i];
            have = true;
        }
    }
    if (have) *out_c = best;
    return have;
}

const float COOLING_TBL_FROM_C[COOLING_TBL_N] = {500.0f, 700.0f, 900.0f, 1100.0f, 1300.0f};

void cooling_report_make(const cooling_est_t *e, const cooling_model_t *kiln_model, float tau_median_s, float volume_l, float safe_c,
                         float ambient_c, cooling_report_t *out)
{
    memset(out, 0, sizeof(*out));
    cooling_model_t m;
    if (kiln_model != NULL && cooling_model_valid(kiln_model)) {
        m = *kiln_model;
        m.src = COOLING_SRC_MEASURED;
    } else if (tau_median_s > 0.0f) {
        cooling_model_from_tau(tau_median_s, &m);
    } else {
        cooling_model_default_for_volume(volume_l, &m);
    }
    out->src = m.src;
    cooling_est_get(e, safe_c, ambient_c, (kiln_model != NULL && cooling_model_valid(kiln_model)) ? kiln_model : NULL, &out->info);
    for (int i = 0; i < COOLING_TBL_N; i++) out->tbl_s[i] = cooling_model_duration_s(&m, COOLING_TBL_FROM_C[i], safe_c, ambient_c);
}

size_t cooling_report_json(const cooling_report_t *r, char *buf, size_t cap)
{
    char rate[16], eta[16];
    if (r->info.rate_valid) snprintf(rate, sizeof(rate), "%.1f", (double)r->info.rate_c_per_h); else snprintf(rate, sizeof(rate), "null");
    if (r->info.eta_valid) snprintf(eta, sizeof(eta), "%lu", (unsigned long)r->info.eta_s); else snprintf(eta, sizeof(eta), "null");
    const int n = snprintf(buf, cap,
                           ",\"cooling\":{\"state\":%d,\"sensor\":%u,\"rate_c_h\":%s,\"eta_s\":%s,\"hot_c\":%.1f,\"safe_c\":%.1f,\"src\":%u,"
                           "\"tbl_s\":[%lu,%lu,%lu,%lu,%lu]}",
                           (int)r->info.state, (unsigned)r->info.sensor, rate, eta, (double)r->info.hot_c, (double)r->info.safe_c, (unsigned)r->src,
                           (unsigned long)r->tbl_s[0], (unsigned long)r->tbl_s[1], (unsigned long)r->tbl_s[2], (unsigned long)r->tbl_s[3],
                           (unsigned long)r->tbl_s[4]);
    if (n < 0 || (size_t)n >= cap) return 0;
    return (size_t)n;
}
