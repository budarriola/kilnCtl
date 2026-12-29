#include "element_watch_feed.h"

#include <math.h>
#include <string.h>

#include "element_watch_state.h"
#include "element_watch_store.h"
#include "esp_attr.h" /* EXT_RAM_BSS_ATTR: telemetry-task-only data, no ISR/DMA/cache-off access */
#include "esp_log.h"

static const char *EWF_TAG = "element_watch";

#define EWF_DEFAULT_GAIN 0.715f /* SaftyFW current_sense.c CS_DEFAULT_GAIN */

typedef enum { EWF_P_NONE = 0, EWF_P_WRITE, EWF_P_ERASE } ewf_persist_t;

/* Every static here is zero-initialised (no .dram0.data) and lives in PSRAM; the telemetry task is the only user. */
static EXT_RAM_BSS_ATTR element_watch_t s_w;
static EXT_RAM_BSS_ATTR bool s_loaded;      /* the file was read (or found absent / bad) */
static EXT_RAM_BSS_ATTR bool s_in_firing;
static EXT_RAM_BSS_ATTR uint8_t s_taint_use;  /* ew_use_t reported when the firing was tainted */
static EXT_RAM_BSS_ATTR bool s_tainted;     /* not a firing of the executor's own (autotune), or the record was cleared in it */
static EXT_RAM_BSS_ATTR bool s_sampled;     /* a current value was taken in this firing */
static EXT_RAM_BSS_ATTR bool s_no_data;     /* a zone was heating hot enough, but no current value was there to take (safety link) */
static EXT_RAM_BSS_ATTR bool s_faulted;     /* a fault or a trip in this firing: not used */
static EXT_RAM_BSS_ATTR bool s_publish;     /* recompute and publish the result */
static EXT_RAM_BSS_ATTR bool s_elig_any;    /* some zone has a usable current sensor (RAM only: a result of "measuring 0 of 6" costs no flash write) */
static EXT_RAM_BSS_ATTR bool s_wait;       /* a failed read or write waits EWF_RETRY_MS */
static EXT_RAM_BSS_ATTR uint8_t s_persist;  /* ewf_persist_t */
static EXT_RAM_BSS_ATTR uint32_t s_wait_until_ms;
static EXT_RAM_BSS_ATTR uint32_t s_wait_ms; /* the last wait, 0 after a success */
static EXT_RAM_BSS_ATTR bool s_armed[EW_MAX_ZONES];   /* a relay-on was seen and not yet ended */
static EXT_RAM_BSS_ATTR uint32_t s_due_ms[EW_MAX_ZONES];
static EXT_RAM_BSS_ATTR uint64_t s_key;               /* run key of the firing under way: a new key is a new firing even with no tick between */
static EXT_RAM_BSS_ATTR uint8_t s_void;               /* zones whose record restarted in this firing: their samples are not used */
static EXT_RAM_BSS_ATTR uint32_t s_prev_hash[EW_MAX_ZONES]; /* the hashes of the previous tick: a change counts only when seen on two ticks in a row */
static EXT_RAM_BSS_ATTR bool s_prev_known;
static EXT_RAM_BSS_ATTR ew_rec_t s_file;                      /* scratch: the file read again after a configuration change */

static bool reached(uint32_t now, uint32_t due)
{
    return (int32_t)(now - due) >= 0;
}

static bool retry_ok(uint32_t now_ms)
{
    return !s_wait || reached(now_ms, s_wait_until_ms);
}

static void retry_later(uint32_t now_ms)
{
    s_wait = true;
    s_wait_ms = s_wait_ms == 0u ? EWF_RETRY_MS : s_wait_ms * 2u;
    if (s_wait_ms > EWF_RETRY_MAX_MS) s_wait_ms = EWF_RETRY_MAX_MS;
    s_wait_until_ms = now_ms + s_wait_ms;
}

uint32_t element_watch_zone_hash(uint8_t zone, uint8_t relay_mask, uint8_t thermo_mask, uint8_t ct_mask)
{
    uint32_t h = 2166136261u;
#define EWF_MIX(b) do { h ^= (uint32_t)(uint8_t)(b); h *= 16777619u; } while (0)
    EWF_MIX(zone);
    EWF_MIX(relay_mask);
    EWF_MIX(thermo_mask);
    EWF_MIX(ct_mask);
#undef EWF_MIX
    return h != 0u ? h : 1u;
}

bool element_watch_zone_eligible(uint8_t zone, uint8_t zone_count, bool installed, bool summed, const uint8_t ct_mask[EW_MAX_ZONES],
                                 const uint8_t relay_mask[EW_MAX_ZONES], const float k_ct[3])
{
    if (zone >= EW_MAX_ZONES || zone >= zone_count || !installed || summed || (ct_mask[zone] & 0x7u) == 0u || relay_mask[zone] == 0u) return false;
    for (uint8_t c = 0; c < 3u; c++)
        if ((ct_mask[zone] & (1u << c)) && !(k_ct[c] > 0.0f)) return false;
    for (uint8_t y = 0; y < zone_count && y < EW_MAX_ZONES; y++)
        if (y != zone && (ct_mask[y] & ct_mask[zone] & 0x7u)) return false;
    return true;
}

float element_watch_zone_cal(uint8_t ct_mask, const float k_ct[3], const float gain[3], const float ct_cal_gain[3])
{
    float sum = 0.0f;
    uint8_t n = 0;
    for (uint8_t c = 0; c < 3u; c++) {
        if (!(ct_mask & (1u << c))) continue;
        if (!(k_ct[c] > 0.0f)) return 0.0f;
        sum += (ct_cal_gain[c] > 0.0f ? ct_cal_gain[c] : 1.0f) / ((gain[c] > 0.0f ? gain[c] : EWF_DEFAULT_GAIN) * k_ct[c]);
        n++;
    }
    return n ? sum / (float)n : 0.0f;
}

/* The record is dropped; a stale file is deleted when it is next idle. A firing under way is not used (its start is not seen). */
static void clear_record(void)
{
    element_watch_clear_record(&s_w);
    s_persist = EWF_P_ERASE;
    s_wait = false;
    s_wait_ms = 0u;
    s_loaded = true; /* what the file held is gone with it: nothing to read */
    s_publish = true;
    if (s_in_firing) { s_tainted = true; s_taint_use = EW_USE_NONE; } /* the record was cleared: nothing to report about this firing */
}

static void load_file(uint32_t now_ms)
{
    ew_rec_t *r = &s_w.rec;
    const ews_read_t rd = element_watch_store_read(r);
    if (rd == EWS_READ_RETRY) {
        retry_later(now_ms);
        memset(r, 0, sizeof(*r));
        return;
    }
    if (rd != EWS_READ_OK) { /* absent, damaged or newer version: start empty, the next write replaces it; nothing is blocked */
        if (rd == EWS_READ_BAD) ESP_LOGW(EWF_TAG, "element record unusable: starting empty");
        memset(r, 0, sizeof(*r));
    }
    s_loaded = true;
    s_wait = false;
    s_wait_ms = 0u;
    s_publish = true;
}

static void do_persist(uint32_t now_ms)
{
    if (s_persist == EWF_P_NONE || s_in_firing) return; /* never during a firing */
    if (!retry_ok(now_ms)) return;
    bool ok;
    if (s_persist == EWF_P_ERASE) {
        ok = element_watch_store_erase();
    } else {
        const uint32_t gen = element_watch_state_gen();
        element_watch_seal(&s_w.rec);
        ok = element_watch_store_write(&s_w.rec, gen);
    }
    if (ok) {
        s_persist = EWF_P_NONE;
        s_wait = false;
        s_wait_ms = 0u;
    } else {
        retry_later(now_ms);
    }
}

static void sample_zones(const ewf_in_t *in)
{
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++) {
        const ewf_zone_in_t *zi = &in->zone[z];
        if (s_void & (1u << z)) continue;
        if (zi->eligible) element_watch_mark_eligible(&s_w, z);
        if (zi->faulted) s_faulted = true;
        const bool heating = in->run == EWF_RUN_RUNNING && zi->eligible && zi->relay_on && zi->temp_valid && zi->temp_c >= EW_BAND_LO_C;
        if (heating && !(in->k4_on && in->relay_known && zi->amps_fresh)) s_no_data = true;
        const bool on = in->run == EWF_RUN_RUNNING && in->k4_on && in->relay_known && zi->eligible && zi->relay_on;
        if (!on) {
            s_armed[z] = false;
            continue;
        }
        if (!s_armed[z]) {
            s_armed[z] = true;
            s_due_ms[z] = in->now_ms + EWF_FIRST_SAMPLE_MS;
        }
        if (!reached(in->now_ms, s_due_ms[z])) continue;
        if (!zi->amps_fresh || !zi->temp_valid || zi->faulted) continue; /* stays due: the first fresh tick takes it */
        if (element_watch_sample(&s_w, z, zi->temp_c, zi->amps)) s_sampled = true;
        s_due_ms[z] = in->now_ms + EWF_SAMPLE_PERIOD_MS;
    }
}

static void firing_ended(const ewf_in_t *in, bool next_run_started)
{
    const bool usable = !s_tainted && !s_faulted && s_loaded && in->cfg_known &&
                        (next_run_started || in->run == EWF_RUN_IDLE || in->run == EWF_RUN_DONE);
    if (usable) {
        for (uint8_t z = 0; z < EW_MAX_ZONES; z++) /* a zone whose configuration changed and is not settled yet adds nothing */
            if (s_w.rec.zone_hash[z] != in->zone_hash[z]) {
                memset(s_w.col[z], 0, sizeof(s_w.col[z]));
                s_w.elig = (uint8_t)(s_w.elig & ~(1u << z));
            }
    }
    uint8_t use = EW_USE_OTHER;
    if (s_faulted) use = EW_USE_FAULT;
    else if (s_tainted) use = s_taint_use;
    else if (usable) {
        const bool no_sensor = s_w.elig == 0u;
        if (element_watch_firing_end(&s_w)) use = EW_USE_USED;
        else if (s_void != 0u) use = EW_USE_SETUP; /* a zone's relays, thermocouple or current channel changed in the firing */
        else if (no_sensor || (!s_sampled && s_no_data)) use = EW_USE_OTHER; /* nothing to measure with: "too short" would be wrong */
        else use = EW_USE_SHORT;
    }
    if (usable && use == EW_USE_USED) {
        s_persist = EWF_P_WRITE;
        s_publish = true;
    }
    if (s_loaded && use != EW_USE_NONE && s_w.rec.last_use != use) { /* the reason is part of the record: written with it, ratios untouched */
        s_w.rec.last_use = use;
        s_persist = EWF_P_WRITE;
        s_publish = true;
    }
    s_in_firing = false;
    s_void = 0u;
    element_watch_collect_clear(&s_w);
    memset(s_armed, 0, sizeof(s_armed));
}

/* Each zone has its own hash (its relays, thermocouple, current channels; not the configuration id, so "save as" keeps the record). A changed one restarts only that zone's record,
 * in memory: the file is replaced at the end of the first counted firing, so switching away and back with no firing in between loses nothing. A change counts
 * only when it is the same on two ticks in a row (the masks are read without a lock) and the configuration is loaded. */
static void sync_zone_hashes(const ewf_in_t *in)
{
    if (!s_loaded || !in->cfg_known) {
        s_prev_known = false;
        return;
    }
    /* A settled change while idle with nothing left to write: the file may hold the record of the configuration that is live now (switched away and back). */
    bool settled = false;
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++)
        if (s_prev_known && s_prev_hash[z] == in->zone_hash[z] && s_w.rec.zone_hash[z] != in->zone_hash[z]) settled = true;
    if (settled && !s_in_firing && in->run != EWF_RUN_RUNNING && in->run != EWF_RUN_PAUSED && s_persist == EWF_P_NONE &&
        element_watch_store_read(&s_file) == EWS_READ_OK) {
        s_w.rec = s_file;
        s_publish = true;
    }
    for (uint8_t z = 0; z < EW_MAX_ZONES; z++) {
        const uint32_t hz = in->zone_hash[z];
        const bool stable = s_prev_known && s_prev_hash[z] == hz;
        s_prev_hash[z] = hz;
        if (!stable || s_w.rec.zone_hash[z] == hz) continue;
        const ew_zone_rec_t *zr = &s_w.rec.zone[z];
        if (zr->n_cand > 0u || zr->has_ref || (s_in_firing && s_w.rec.zone_hash[z] != 0u)) { /* also with nothing stored yet: the samples so far are of the old wiring */
            element_watch_clear_zone(&s_w, z);
            if (s_in_firing) s_void |= (uint8_t)(1u << z);
        }
        s_w.rec.zone_hash[z] = hz;
        s_publish = true;
    }
    s_prev_known = true;
}

void element_watch_feed_tick(const ewf_in_t *in)
{
    const bool active = in->run == EWF_RUN_RUNNING || in->run == EWF_RUN_PAUSED;
    if (element_watch_state_take_clear()) clear_record();
    if (!s_loaded && retry_ok(in->now_ms) && !(s_wait && active)) load_file(in->now_ms); /* a second attempt never in a firing */
    sync_zone_hashes(in);
    {
        bool any = false; /* AGEFW-3 (L9): with sensors and an empty record the card says "measuring", also after "Measure again" and a reload, with no file written for it */
        for (uint8_t z = 0; z < EW_MAX_ZONES; z++) any = any || in->zone[z].eligible;
        if (any != s_elig_any) { s_elig_any = any; s_publish = true; }
    }
    if (s_loaded) /* a new sensor factor (heater test, corrected calibration): the record keeps its own, later firings are converted to it */
        for (uint8_t z = 0; z < EW_MAX_ZONES; z++)
            if (in->zone[z].eligible && element_watch_set_cal(&s_w, z, in->zone[z].cal) && s_in_firing) { s_tainted = true; s_taint_use = EW_USE_SETUP; } /* its samples are a mix of both factors */
    if (active && s_in_firing && in->run_key != s_key) firing_ended(in, true); /* back to back: the next run started with no tick between */
    if (active && !s_in_firing) { /* a start, or the first tick seen after a restart in mid firing */
        s_key = in->run_key;
        s_void = 0u;
        element_watch_collect_clear(&s_w);
        s_in_firing = true;
        s_tainted = false;
        s_taint_use = EW_USE_OTHER;
        s_sampled = false;
        s_no_data = false;
        s_faulted = false;
        memset(s_armed, 0, sizeof(s_armed));
    }
    if (s_in_firing) {
        if (in->autotune) { s_tainted = true; s_taint_use = EW_USE_OTHER; }
        if (in->run == EWF_RUN_FAULTED) s_faulted = true;
        if (active) sample_zones(in);
        else firing_ended(in, false);
    }
    if (s_publish && s_loaded) {
        ew_out_t out;
        element_watch_evaluate(&s_w.rec, &out);
        if (out.state == EW_ST_NONE && s_elig_any) { /* nothing recorded yet but a sensor to record with: the first firings are being counted */
            out.state = EW_ST_MEASURING;
            out.counted = 0u;
            out.needed = (uint8_t)EW_REF_N;
            out.stage = 0u;
        }
        element_watch_state_publish(&out);
        s_publish = false;
    }
    do_persist(in->now_ms);
}

const element_watch_t *element_watch_feed_peek_for_test(void)
{
    return &s_w;
}

bool element_watch_feed_dirty_for_test(void)
{
    return s_persist != EWF_P_NONE;
}

void element_watch_feed_reset_for_test(void)
{
    memset(&s_w, 0, sizeof(s_w));
    element_watch_collect_clear(&s_w);
    s_sampled = s_no_data = false;
    s_loaded = s_in_firing = s_tainted = s_faulted = s_publish = s_wait = s_elig_any = false;
    s_taint_use = 0u;
    s_persist = EWF_P_NONE;
    s_wait_until_ms = 0;
    s_wait_ms = 0u;
    s_key = 0u;
    s_void = 0u;
    s_prev_known = false;
    memset(s_prev_hash, 0, sizeof(s_prev_hash));
    memset(s_armed, 0, sizeof(s_armed));
    memset(s_due_ms, 0, sizeof(s_due_ms));
}
