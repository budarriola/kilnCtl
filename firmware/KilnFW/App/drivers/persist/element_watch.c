#include "element_watch.h"

#include <math.h>
#include <string.h>

#include "kiln/kiln_crc32.h"

_Static_assert(sizeof(ew_rec_t) <= 2048u, "record must fit the pref_cfg_fs large-item cap");
_Static_assert(sizeof(ew_rec_t) % 4u == 0u, "record has no tail padding (the CRC covers every byte)");
_Static_assert(sizeof(ew_out_t) == 8u, "ew_out_t is one plain 8-byte struct");

void element_watch_init(element_watch_t *w)
{
    memset(w, 0, sizeof(*w));
    element_watch_collect_clear(w);
}

void element_watch_collect_clear(element_watch_t *w)
{
    memset(w->col, 0, sizeof(w->col));
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++)
        for (uint8_t b = 0; b < EW_BANDS; b++) w->col[z][b].stride = 1u;
    w->elig = 0u;
}

void element_watch_clear_record(element_watch_t *w)
{
    uint32_t hash[EW_MAX_ZONES];
    memcpy(hash, w->rec.zone_hash, sizeof(hash));
    memset(&w->rec, 0, sizeof(w->rec));
    memcpy(w->rec.zone_hash, hash, sizeof(hash));
}

void element_watch_clear_zone(element_watch_t *w, uint8_t zone)
{
    if (zone >= EW_MAX_ZONES) return;
    memset(&w->rec.zone[zone], 0, sizeof(w->rec.zone[zone]));
    for (uint8_t i = 0; i < EW_HIST; i++) w->rec.hist[i].r[zone] = 0.0f;
    w->rec.missing = (uint8_t)(w->rec.missing & ~(1u << zone));
    w->rec.dark = (uint8_t)(w->rec.dark & ~(1u << zone));
    w->rec.stepped = (uint8_t)(w->rec.stepped & ~(1u << zone));
    memset(w->col[zone], 0, sizeof(w->col[zone]));
    w->elig = (uint8_t)(w->elig & ~(1u << zone));
}

bool element_watch_set_cal(element_watch_t *w, uint8_t zone, float cal)
{
    if (zone >= EW_MAX_ZONES || !isfinite(cal) || !(cal > 0.0f)) return false;
    ew_zone_rec_t *zr = &w->rec.zone[zone];
    const float prev = w->cal_now[zone];
    w->cal_now[zone] = cal;
    if (!(zr->cal > 0.0f) || (zr->n_cand == 0u && !zr->has_ref)) zr->cal = cal; /* nothing stored in another factor */
    return prev > 0.0f && fabsf(cal / prev - 1.0f) >= 0.001f;
}

void element_watch_mark_eligible(element_watch_t *w, uint8_t zone)
{
    if (zone < EW_MAX_ZONES) w->elig |= (uint8_t)(1u << zone);
}

bool element_watch_sample(element_watch_t *w, uint8_t zone, float temp_c, float amps)
{
    if (zone >= EW_MAX_ZONES || !isfinite(temp_c) || !isfinite(amps) || amps < 0.0f) return false;
    if (temp_c < EW_BAND_LO_C || temp_c >= EW_BAND_LO_C + EW_BAND_W_C * (float)EW_BANDS) return false;
    const uint8_t bi = (uint8_t)((temp_c - EW_BAND_LO_C) / EW_BAND_W_C);
    ew_band_t *b = &w->col[zone][bi];
    float c = amps * 100.0f + 0.5f;
    const uint16_t cv = c >= 65535.0f ? 65535u : (uint16_t)c;
    if (b->stride == 0u) b->stride = 1u;
    if (b->total < 65535u) b->total++;
    b->acc += cv;
    b->acc_n++;
    if (b->acc_n < b->stride) return true;
    if (b->n >= EW_BAND_SAMPLES) { /* full: merge neighbouring bins in pairs, double the stride (the bin under way is now half complete) */
        for (uint8_t i = 0; i < EW_BAND_SAMPLES / 2u; i++) b->v[i] = (uint16_t)(((uint32_t)b->v[2u * i] + b->v[2u * i + 1u] + 1u) / 2u);
        b->n = (uint8_t)(EW_BAND_SAMPLES / 2u);
        b->stride = (uint16_t)(b->stride * 2u);
        if (b->acc_n < b->stride) return true;
    }
    b->v[b->n++] = (uint16_t)((b->acc + b->acc_n / 2u) / b->acc_n);
    b->acc = 0u;
    b->acc_n = 0u;
    return true;
}

static void sort_u16(uint16_t *a, uint8_t n)
{
    for (uint8_t i = 1; i < n; i++) {
        const uint16_t x = a[i];
        int j = (int)i - 1;
        while (j >= 0 && a[j] > x) {
            a[j + 1] = a[j];
            j--;
        }
        a[j + 1] = x;
    }
}

float element_watch_band_median(const ew_band_t *b)
{
    if (b->total < EW_MIN_N) return NAN;
    uint16_t t[EW_BAND_SAMPLES + 1u];
    uint8_t n = b->n;
    memcpy(t, b->v, (size_t)n * sizeof(t[0]));
    if (b->acc_n > 0u && (uint32_t)b->acc_n * 2u >= b->stride) t[n++] = (uint16_t)((b->acc + b->acc_n / 2u) / b->acc_n); /* a bin at least half full counts */
    else if (n == 0u) t[n++] = (uint16_t)((b->acc + b->acc_n / 2u) / b->acc_n); /* fewer than a bin so far: its mean */
    if (n == 0u) return NAN;
    sort_u16(t, n);
    const float m = (n & 1u) ? (float)t[n / 2u] : 0.5f * ((float)t[n / 2u - 1u] + (float)t[n / 2u]);
    return m * 0.01f;
}

/* numpy.median over n floats (the mean of the two middle values for even n). n <= 8. */
static float median_f(const float *in, uint8_t n)
{
    float t[8];
    if (n == 0u || n > 8u) return NAN;
    memcpy(t, in, (size_t)n * sizeof(float));
    for (uint8_t i = 1; i < n; i++) {
        const float x = t[i];
        int j = (int)i - 1;
        while (j >= 0 && t[j] > x) {
            t[j + 1] = t[j];
            j--;
        }
        t[j + 1] = x;
    }
    return (n & 1u) ? t[n / 2u] : 0.5f * (t[n / 2u - 1u] + t[n / 2u]);
}

static uint16_t to_centi(float a)
{
    const float c = a * 100.0f + 0.5f;
    return c <= 0.0f ? 0u : (c >= 65535.0f ? 65535u : (uint16_t)c);
}

/* Reference: per band the median of the candidates that have a value (np.nanmedian); a band no candidate has stays 0. */
static void build_ref(ew_zone_rec_t *zr)
{
    for (uint8_t b = 0; b < EW_BANDS; b++) {
        float v[EW_REF_N];
        uint8_t n = 0;
        for (uint8_t k = 0; k < zr->n_cand; k++)
            if (zr->band[k][b] != 0u) v[n++] = (float)zr->band[k][b];
        zr->ref[b] = n ? to_centi(median_f(v, n) * 0.01f) : 0u;
    }
    zr->has_ref = 1u;
}

/* Ratio of one firing's band medians to the reference: the median over the bands both have, NAN under EW_MIN_BANDS of them. */
static float zone_ratio(const ew_zone_rec_t *zr, const float *bm)
{
    float q[EW_BANDS];
    uint8_t n = 0;
    for (uint8_t b = 0; b < EW_BANDS; b++)
        if (isfinite(bm[b]) && zr->ref[b] != 0u) q[n++] = bm[b] / ((float)zr->ref[b] * 0.01f);
    if (n < EW_MIN_BANDS) return NAN;
    return median_f(q, n);
}

/* Median ratio of candidate i to candidate j over the bands both have, NAN under two shared bands. */
static float pair_ratio(const ew_zone_rec_t *zr, uint8_t i, uint8_t j)
{
    float q[EW_BANDS];
    uint8_t n = 0;
    for (uint8_t b = 0; b < EW_BANDS; b++)
        if (zr->band[i][b] != 0u && zr->band[j][b] != 0u) q[n++] = (float)zr->band[i][b] / (float)zr->band[j][b];
    return n < EW_MIN_BANDS ? NAN : median_f(q, n);
}

/* Two reference candidates agree: median ratio over the bands both have within EW_REF_AGREE; fewer than two shared bands cannot tell (agree). */
static bool cand_agree(const ew_zone_rec_t *zr, uint8_t i, uint8_t j)
{
    const float m = pair_ratio(zr, i, j);
    return !isfinite(m) || (m >= EW_REF_AGREE && m <= 1.0f / EW_REF_AGREE);
}

/* The loss came right after the first firing: the second and the third are both far below it. A current is never too high by chance, so the first one is
 * the good one; dropping it as the odd one made the weakened element the reference and nothing was ever shown. */
static bool lost_after_first(const ew_zone_rec_t *zr)
{
    const float r1 = pair_ratio(zr, 1, 0), r2 = pair_ratio(zr, 2, 0);
    return isfinite(r1) && isfinite(r2) && r1 <= EW_REF_LOST && r2 <= EW_REF_LOST;
}

/* Median ratio of the newest candidate (index 2) to the two before it, over all bands they share. */
static float newest_ratio(const ew_zone_rec_t *zr)
{
    float q[EW_BANDS];
    uint8_t n = 0;
    for (uint8_t b = 0; b < EW_BANDS; b++) {
        const uint16_t o = zr->band[0][b] != 0u ? zr->band[0][b] : zr->band[1][b];
        if (o != 0u && zr->band[2][b] != 0u) q[n++] = (float)zr->band[2][b] / (float)o;
    }
    return n ? median_f(q, n) : 1.0f;
}

/* The candidate that agrees with neither of the other two (no two agree: the oldest), -1 when the three can make a reference. */
static int8_t odd_candidate(const ew_zone_rec_t *zr)
{
    const bool a01 = cand_agree(zr, 0, 1), a02 = cand_agree(zr, 0, 2), a12 = cand_agree(zr, 1, 2);
    if (!a01 && !a02) return 0;
    if (!a01 && !a12) return 1;
    if (!a02 && !a12) return 2;
    return -1;
}

/* median of a zone's ratios before the last firing, 1 (its reference) when there is none */
static float earlier_ratio(const ew_rec_t *rec, uint8_t n_hist, uint8_t z)
{
    float pv[EW_HIST];
    uint8_t np = 0;
    for (uint8_t i = 0; i + 1u < n_hist; i++)
        if (rec->hist[i].r[z] > 0.0f) pv[np++] = rec->hist[i].r[z];
    return np > 0u ? median_f(pv, np) : 1.0f;
}

bool element_watch_firing_end(element_watch_t *w)
{
    ew_rec_t *rec = &w->rec;
    float r[EW_MAX_ZONES];
    bool changed = false;
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++) {
        r[z] = NAN;
        float bm[EW_BANDS];
        uint8_t n_on = 0, n_seen = 0; /* bands with a heater current, bands measured */
        for (uint8_t b = 0; b < EW_BANDS; b++) {
            bm[b] = element_watch_band_median(&w->col[z][b]);
            if (isfinite(bm[b])) n_seen++;
            if (isfinite(bm[b]) && bm[b] >= EW_MIN_ON_A) n_on++;
        }
        ew_zone_rec_t *zr = &rec->zone[z];
        const bool no_current = n_seen >= EW_MIN_BANDS && n_on == 0u;
        const uint8_t dark = (uint8_t)(!zr->has_ref && no_current ? 1u << z : 0u);
        if ((n_seen >= EW_MIN_BANDS || !(w->elig & (1u << z))) && (rec->dark & (1u << z)) != dark) { /* a dead zone that never got a reference must not hide */
            rec->dark = (uint8_t)((rec->dark & ~(1u << z)) | dark);
            changed = true;
        }
        if (zr->cal > 0.0f && w->cal_now[z] > 0.0f) /* the stored bands keep the factor they were measured with */
            for (uint8_t b = 0; b < EW_BANDS; b++) bm[b] *= zr->cal / w->cal_now[z];
        if (!zr->has_ref) { /* one of this zone's first valid firings: a reference candidate, when it could be compared later (two bands) */
            if (no_current && zr->n_cand == EW_REF_N - 1u && cand_agree(zr, 0, 1)) { /* two good firings, then nothing: the second time it is a dead element */
                changed = true;
                if (zr->low == 0u) {
                    zr->low = 1u;
                    continue;
                }
                build_ref(zr);
                r[z] = EW_R_MIN;
                rec->dark = (uint8_t)(rec->dark & ~(1u << z));
                continue;
            }
            if (n_on < EW_MIN_BANDS) continue;
            changed = true;
            const float min_on = zr->cal > 0.0f && w->cal_now[z] > 0.0f ? EW_MIN_ON_A * zr->cal / w->cal_now[z] : EW_MIN_ON_A;
            for (uint8_t b = 0; b < EW_BANDS; b++)
                if (bm[b] < min_on) bm[b] = NAN;
            if (zr->n_cand < EW_REF_N) {
                for (uint8_t b = 0; b < EW_BANDS; b++) zr->band[zr->n_cand][b] = isfinite(bm[b]) ? to_centi(bm[b]) : 0u;
                zr->n_cand++;
            }
            if (zr->n_cand >= EW_REF_N) {
                const int8_t odd = odd_candidate(zr);
                const float nr = newest_ratio(zr);
                if (lost_after_first(zr)) {
                    memset(zr->band[1], 0, (EW_REF_N - 1u) * sizeof(zr->band[0]));
                    zr->n_cand = 1u;
                    build_ref(zr);
                    r[z] = zone_ratio(zr, bm);
                } else if (odd < 0) {
                    build_ref(zr);
                } else if (odd == 2 && nr < 1.0f && zr->low != 0u) { /* two firings in a row far below the two before: a loss while measuring, not an odd firing */
                    memset(zr->band[EW_REF_N - 1u], 0, sizeof(zr->band[0]));
                    zr->n_cand = (uint8_t)(EW_REF_N - 1u);
                    build_ref(zr);
                    r[z] = zone_ratio(zr, bm);
                } else { /* one firing was not like the others (a breaker off): measure one more. The newest far above the two before: those were the
                          * odd ones, the oldest goes; dropping the newest every time would never end. */
                    const uint8_t drop = odd == 2 && nr > 1.0f ? 0u : (uint8_t)odd;
                    zr->low = odd == 2 && nr < 1.0f ? 1u : 0u;
                    for (uint8_t k = drop; k + 1u < EW_REF_N; k++) memcpy(zr->band[k], zr->band[k + 1u], sizeof(zr->band[k]));
                    memset(zr->band[EW_REF_N - 1u], 0, sizeof(zr->band[0]));
                    zr->n_cand = (uint8_t)(EW_REF_N - 1u);
                }
            }
        } else {
            r[z] = zone_ratio(zr, bm);
            if (r[z] < EW_R_MIN) r[z] = EW_R_MIN; /* relay on and no current at all: a dead element, not "no ratio" */
        }
    }
    float have[EW_MAX_ZONES];
    uint8_t nh = 0;
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++)
        if (isfinite(r[z])) have[nh++] = r[z];
    if (nh == 0u) return changed; /* no ratio (no sensor, stale data, too short a firing): the last result stays */
    rec->missing = 0u;
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++)
        if (rec->zone[z].has_ref && (w->elig & (1u << z)) && !isfinite(r[z])) rec->missing |= (uint8_t)(1u << z);
    if (rec->n_hist >= EW_HIST) {
        memmove(&rec->hist[0], &rec->hist[1], (EW_HIST - 1u) * sizeof(rec->hist[0]));
        rec->n_hist = (uint8_t)(EW_HIST - 1u);
    }
    ew_hist_t *h = &rec->hist[rec->n_hist++];
    memset(h, 0, sizeof(*h));
    h->C = median_f(have, nh);
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++) h->r[z] = isfinite(r[z]) ? r[z] : 0.0f;
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++) {
        if (!(h->r[z] > 0.0f)) continue; /* not measured: as it was */
        if (h->r[z] > EW_OWN_STEP_THR) rec->stepped = (uint8_t)(rec->stepped & ~(1u << z));
        else if (h->r[z] <= earlier_ratio(rec, rec->n_hist, z) * EW_ONE_ZONE_DROP) rec->stepped |= (uint8_t)(1u << z);
    }
    if (rec->n_post < 65535u) rec->n_post++;
    rec->last_ok = 1u;
    return true;
}

static uint8_t round5(float pct)
{
    if (!(pct > 0.0f)) return 0u;
    const float v = floorf(pct / 5.0f + 0.5f) * 5.0f;
    return v >= 100.0f ? 100u : (uint8_t)v;
}

/* a zone against the others in one history entry: r / C, only when 3 zones have a ratio (cur.py: len(have) >= 3) */
static bool entry_d(const ew_hist_t *h, uint8_t z, float *d)
{
    uint8_t n = 0;
    for (uint8_t k = 0; k < EW_MAX_ZONES; k++)
        if (h->r[k] > 0.0f) n++;
    if (n < 3u || !(h->r[z] > 0.0f) || !(h->C > 0.0f)) return false;
    *d = h->r[z] / h->C;
    return true;
}

/* For "this zone is weaker": as entry_d(); with exactly two zones the ratio to the stronger one. The supply cancels here too. The kiln figure of two zones
 * is their mean, so a zone that lost 20 to 30 percent while the other is healthy could stay hidden behind a higher supply for ever. */
static bool entry_rel(const ew_hist_t *h, uint8_t z, float *d)
{
    if (entry_d(h, z, d)) return true;
    uint8_t n = 0;
    float top = 0.0f;
    for (uint8_t k = 0; k < EW_MAX_ZONES; k++) {
        if (!(h->r[k] > 0.0f)) continue;
        n++;
        if (h->r[k] > top) top = h->r[k];
    }
    if (n != 2u || !(h->r[z] > 0.0f) || top >= EW_IMPROVE_THR) return false; /* the other one rose (repaired or replaced after a weak reference): this one is not weak */
    *d = h->r[z] / top;
    return true;
}

static bool no_result(ew_out_t *out, uint8_t mask)
{
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++)
        if (mask & (1u << z)) {
            out->state = EW_ST_NO_RESULT;
            out->zone = z;
            return true;
        }
    return false;
}

void element_watch_evaluate(const ew_rec_t *rec, ew_out_t *out)
{
    memset(out, 0, sizeof(*out));
    out->last_use = rec->last_use <= EW_USE_OTHER ? rec->last_use : (uint8_t)EW_USE_NONE;
    const uint8_t n_hist = rec->n_hist > EW_HIST ? (uint8_t)EW_HIST : rec->n_hist;
    uint8_t refs_max = 0, any_rec = 0;
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++) {
        const uint8_t c = rec->zone[z].has_ref ? (uint8_t)EW_REF_N : rec->zone[z].n_cand;
        if (c > refs_max) refs_max = c;
        if (c > 0u) any_rec = 1u;
    }
    if (!any_rec) {
        if (!no_result(out, rec->dark)) out->state = EW_ST_NONE;
        return;
    }
    /* the last counted firing: a step or a swapped wire (rules.state, "single firing step") */
    if (rec->last_ok && n_hist >= 1u) {
        const ew_hist_t *h = &rec->hist[n_hist - 1u];
        float lo = 2.0f, hi = 0.0f;
        int8_t lo_z = -1, hi_z = -1;
        uint8_t n_r = 0;
        for (uint8_t z = 0; z < EW_MAX_ZONES; z++)
            if (h->r[z] > 0.0f) n_r++;
        uint8_t mask = 0;
        float worst = 2.0f; /* the lowest ratio (own, or against the others) among the zones that stepped */
        int8_t worst_z = -1;
        if (n_r >= 3u) {
            for (uint8_t z = 0; z < EW_MAX_ZONES; z++) {
                float d;
                if (!entry_d(h, z, &d)) continue;
                if (d <= EW_STEP_THR && d < lo) { lo = d; lo_z = (int8_t)z; }
                if (d >= 1.0f / EW_STEP_THR && d > hi) { hi = d; hi_z = (int8_t)z; }
            }
            /* rules.py takes lows[0] and highs[0] of the zone-ordered lists; with two zones moving this is the first of each */
            if (lo_z >= 0 && hi_z >= 0) {
                float first_lo = 0.0f, first_hi = 0.0f;
                for (uint8_t z = 0; z < EW_MAX_ZONES; z++) {
                    float d;
                    if (!entry_d(h, z, &d)) continue;
                    if (first_lo == 0.0f && d <= EW_STEP_THR) first_lo = d;
                    if (first_hi == 0.0f && d >= 1.0f / EW_STEP_THR) first_hi = d;
                }
                /* swapped sensors: one zone really reads more than before. Two zones that both lost, by different amounts, are no swap. */
                const float rh = h->r[hi_z];
                const bool rose = rh >= EW_SWAP_RISE || rh >= EW_SWAP_RISE * earlier_ratio(rec, n_hist, (uint8_t)hi_z);
                if (rose && fabsf(first_lo * first_hi - 1.0f) <= EW_SWAP_TOL * 2.0f) {
                    out->state = EW_ST_WIRING;
                    out->zone = (uint8_t)lo_z;
                    return;
                }
            }
            for (uint8_t z = 0; z < EW_MAX_ZONES; z++) {
                float d;
                if (!entry_d(h, z, &d) || d > EW_STEP_THR) continue;
                mask |= (uint8_t)(1u << z);
                if (d < worst) { worst = d; worst_z = (int8_t)z; }
            }
        } else {
            /* one or two zones with a ratio: no "others" to compare with; the zone's own ratio fell to the step level and well under its earlier ones */
            for (uint8_t z = 0; z < EW_MAX_ZONES; z++) {
                const float rz = h->r[z];
                if (!(rz > 0.0f) || rz > EW_ONE_ZONE_STEP_THR) continue;
                if (rz > earlier_ratio(rec, n_hist, z) * EW_ONE_ZONE_DROP) continue;
                mask |= (uint8_t)(1u << z);
                if (rz < worst) { worst = rz; worst_z = (int8_t)z; }
            }
        }
        /* a zone's own ratio this low, well under its earlier ones, is a step whatever the others do: the supply cannot take a quarter off one firing (several
         * zones may fail together). Without the second condition elements that aged slowly by a quarter would be called broken for ever. */
        for (uint8_t z = 0; z < EW_MAX_ZONES; z++) {
            const float rz = h->r[z];
            if (!(rz > 0.0f) || rz > EW_OWN_STEP_THR || !(rec->stepped & (1u << z))) continue;
            mask |= (uint8_t)(1u << z);
            if (rz < worst) { worst = rz; worst_z = (int8_t)z; }
        }
        if (mask != 0u && worst_z >= 0) {
            out->state = EW_ST_STEP;
            out->zone = (uint8_t)worst_z;
            out->zones = mask;
            out->percent = round5((1.0f - worst) * 100.0f);
            return;
        }
    }
    if (rec->n_post < EW_NEED_POST) {
        if (no_result(out, rec->dark)) return;
        out->state = EW_ST_MEASURING;
        out->needed = (uint8_t)(refs_max < EW_REF_N ? EW_REF_N : EW_NEED_POST);
        out->stage = refs_max < EW_REF_N ? 0u : 1u;
        out->counted = refs_max < EW_REF_N ? refs_max : (uint8_t)rec->n_post;
        return;
    }
    float cs[EW_HIST];
    for (uint8_t i = 0; i < n_hist; i++) cs[i] = rec->hist[i].C;
    const uint8_t n3 = n_hist < 3u ? n_hist : 3u;
    const float m3 = median_f(&cs[n_hist - n3], n3);
    const uint8_t n5 = n_hist < EW_FIG_N ? n_hist : (uint8_t)EW_FIG_N;
    const float m5 = median_f(&cs[n_hist - n5], n5);
    /* one zone against the others, median of its last 2 firings (both must have it) */
    int8_t zlow = -1;
    float zlow_d = 2.0f;
    if (n_hist >= 2u) {
        for (uint8_t z = 0; z < EW_MAX_ZONES; z++) {
            float d1, d2;
            if (!entry_rel(&rec->hist[n_hist - 1u], z, &d1) || !entry_rel(&rec->hist[n_hist - 2u], z, &d2)) continue;
            const float dz = 0.5f * (d1 + d2);
            if (d1 > EW_ZONE_THR) continue; /* the last firing was good again (a breaker was off, an element was replaced): not weaker now */
            if (dz <= EW_ZONE_THR && dz < zlow_d) { zlow_d = dz; zlow = (int8_t)z; }
        }
    }
    if (zlow >= 0) {
        out->state = EW_ST_ZONE_WEAKER;
        out->zone = (uint8_t)zlow;
        out->percent = round5((1.0f - zlow_d) * 100.0f);
        return;
    }
    if (m3 <= EW_LOSS_THR) {
        out->state = EW_ST_WEAKER;
        const uint8_t p = round5((1.0f - m5) * 100.0f);
        out->percent = p < 5u ? 5u : p;
        return;
    }
    if (m3 >= EW_IMPROVE_THR) {
        out->state = EW_ST_STRONGER;
        const uint8_t p = round5((m5 - 1.0f) * 100.0f);
        out->percent = p < 5u ? 5u : p;
        return;
    }
    if (no_result(out, (uint8_t)(rec->missing | rec->dark))) return;
    out->state = EW_ST_NORMAL;
}

void element_watch_seal(ew_rec_t *r)
{
    r->magic = EW_MAGIC;
    r->version = (uint16_t)EW_VERSION;
    r->body_len = (uint16_t)(sizeof(*r) - EW_HDR_LEN);
    r->crc = kiln_crc32_le(0u, (const uint8_t *)r + EW_HDR_LEN, sizeof(*r) - EW_HDR_LEN);
}

bool element_watch_rec_valid(const ew_rec_t *r, size_t len)
{
    if (r == NULL || len != sizeof(*r)) return false;
    if (r->magic != EW_MAGIC || r->version != EW_VERSION) return false;
    if (r->body_len != sizeof(*r) - EW_HDR_LEN) return false;
    if (r->crc != kiln_crc32_le(0u, (const uint8_t *)r + EW_HDR_LEN, sizeof(*r) - EW_HDR_LEN)) return false;
    if (r->n_hist > EW_HIST) return false;
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++) {
        if (r->zone[z].n_cand > EW_REF_N || r->zone[z].has_ref > 1u) return false;
        if (!isfinite(r->zone[z].cal) || r->zone[z].cal < 0.0f) return false;
    }
    for (uint8_t i = 0; i < r->n_hist; i++) {
        if (!isfinite(r->hist[i].C) || r->hist[i].C < 0.0f) return false;
        for (uint8_t z = 0; z < EW_MAX_ZONES; z++)
            if (!isfinite(r->hist[i].r[z]) || r->hist[i].r[z] < 0.0f) return false;
    }
    return true;
}
