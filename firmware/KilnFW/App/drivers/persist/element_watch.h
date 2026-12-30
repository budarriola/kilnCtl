#ifndef ELEMENT_WATCH_H
#define ELEMENT_WATCH_H
/* AGEWATCH part 1 (AGEFW-1): how strongly do the heater elements heat now, against the same zone's own first three valid firings.
 * PURE LOGIC: no ESP, RTOS, flash or clock call (host tested against docs/sim/data/agewatch/proto1c/cur.py and rules.py; the numbers below
 * are the ones in rules.py and the study's "Thresholds" table, kept in this one header).
 *
 * HARD RULE: this module only measures and reports. Nothing in the guards, trips, start refusals, duty, gains or the safety link may read it
 * (tools/check_element_watch_isolation.ps1 holds an allow-list of the files that may include it). No decision uses a stored normal current as a ratio:
 * the comparison is the zone's own reference, nothing else.
 *
 * Per zone and 200 C band the feed adds on-current samples while a firing runs (element_watch_sample). At the end of a usable firing
 * (element_watch_firing_end) each band median is formed; the first EW_REF_N firings of a zone make its reference (per-band median), later firings give
 * the ratio r[z] (median over the shared bands of band / reference). Kiln figure C = median of the zones' r (the part common to all zones: supply
 * or ageing); with 3 zones d[z] = r[z] / C is one zone against the others. element_watch_evaluate() turns the record into one plain struct. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EW_MAX_ZONES 3u
#define EW_BANDS 6u
#define EW_BAND_LO_C 150.0f /* bands 150-350-550-750-950-1150-1350 C */
#define EW_BAND_W_C 200.0f
#define EW_BAND_SAMPLES 64u /* samples kept per zone and band; full: every second one is dropped and the stride doubles */
#define EW_HIST 5u

/* ---- rules.py (one place) ---- */
#define EW_MIN_N 8u              /* samples (arrivals) in a band before it counts */
#define EW_MIN_BANDS 2u          /* bands shared with the reference */
#define EW_REF_N 3u              /* a zone's reference = its first 3 valid firings */
#define EW_NEED_POST 3u          /* firings with a ratio before a kiln figure is shown (before: "measuring") */
#define EW_LOSS_THR 0.92f        /* median of the last 3 kiln ratios at or below: "weaker than when new" */
#define EW_FIG_N 5u              /* the shown number is the median of the last 5 (or fewer) kiln ratios, rounded to 5 points */
#define EW_ZONE_THR 0.90f        /* a zone against the others (two zones: against the stronger one; median of its last 2 firings) at or below: "this zone is weaker" */
#define EW_STEP_THR 0.85f        /* one firing: a zone against the others at or below: "current dropped" */
#define EW_SWAP_TOL 0.06f        /* two zones in opposite directions, product within 2 x this of 1: wiring changed, not a fault */
#define EW_IMPROVE_THR 1.10f     /* median of the last 3 kiln ratios at or above: "stronger than when measured" */
/* The one-firing step needs 3 zones with a ratio for its "others"; in one- and two-zone kilns a zone's own ratio at or below this, and 12 percent under the median of its
 * earlier ratios, is a step (study: "one-zone kilns: the zone's own ratio at or below 0.88"). The supply alone moves one firing against another by at most
 * 0.95 / 1.03 = 0.92, so it never makes a step, not even on an element that has slowly aged; a quarter lost (0.75 x 1.03 / 0.95 = 0.81) always does. */
#define EW_ONE_ZONE_STEP_THR 0.88f
#define EW_ONE_ZONE_DROP 0.88f
#define EW_OWN_STEP_THR 0.75f    /* a zone's own ratio at or below this, reached by a drop of EW_ONE_ZONE_DROP under its earlier ratios, is a step whatever the others do (slow ageing this far is not) */
#define EW_MIN_ON_A 0.5f         /* a band median below this is "no current": never a reference; against a reference it is a dead element */
#define EW_R_MIN 0.001f          /* a measured ratio is stored at least this large (0 in the history means "no ratio") */
#define EW_SWAP_RISE 1.08f       /* ... and one zone's own ratio really rose by this much (two zones that both lost are no swap) */
#define EW_REF_LOST 0.88f        /* second and third reference firing both at or below this against the first: the loss came after the first (the supply alone gives 0.92, a 20 percent loss at most 0.80 x 1.03 / 0.95 = 0.87) */
#define EW_REF_AGREE 0.85f       /* the reference firings of a zone agree within this factor; the odd one out is dropped and measured again */

typedef enum {
    EW_ST_NONE = 0,   /* nothing to say: no usable current sensing and no record */
    EW_ST_MEASURING,  /* stage 0: reference firings counted / EW_REF_N; stage 1: ratios counted / EW_NEED_POST */
    EW_ST_NORMAL,
    EW_ST_WEAKER,     /* all zones: percent less current than when measured */
    EW_ST_STRONGER,   /* percent more */
    EW_ST_ZONE_WEAKER,/* zone, percent against the others */
    EW_ST_STEP,       /* zone, percent drop in the last firing (failed element, changed wire or sensor) */
    EW_ST_WIRING,     /* two sensors moved in opposite directions: probably swapped */
    EW_ST_NO_RESULT   /* zone: no measurement in the last firing */
} ew_state_t;

/* Why the most recent finished firing did or did not count (ew_out_t.last_use, persisted in the record, cleared with it). */
typedef enum {
    EW_USE_NONE = 0,  /* no firing finished since the record was empty or cleared */
    EW_USE_USED,      /* the last firing was used for the measurement */
    EW_USE_FAULT,     /* not used: the firing ended with a fault (a zone guard tripped, run faulted) */
    EW_USE_SHORT,     /* not used: too short or not hot enough (no zone had enough samples in enough bands) */
    EW_USE_SETUP,     /* not used: the sensor setup (calibration factor, or a zone's relays, thermocouple or current channel) changed during the firing */
    EW_USE_OTHER      /* not used: autotune, an unloaded configuration, no usable current sensor, no current values from the safety link or anything else */
} ew_use_t;

/* The one plain struct later packages show. percent is rounded to 5 and 0 for states without a number. */
typedef struct {
    uint8_t state;   /* ew_state_t */
    uint8_t zone;    /* 0-based, for ZONE_WEAKER / STEP / NO_RESULT */
    uint8_t percent;
    uint8_t counted; /* MEASURING: firings counted ... */
    uint8_t needed;  /* ... of this many (EW_REF_N or EW_NEED_POST) */
    uint8_t stage;   /* MEASURING: 0 reference, 1 first result */
    uint8_t zones;   /* STEP: bit mask of every zone that stepped in the last firing (zone = the worst of them) */
    uint8_t last_use; /* ew_use_t: whether the most recent finished firing was used, and if not why */
} ew_out_t;

/* ---- persisted record (one small versioned file, CRC over the body) ---- */
#define EW_MAGIC 0x31575745u /* "EWW1" little endian */
#define EW_VERSION 2u
#define EW_HDR_LEN 12u

typedef struct {
    uint16_t band[EW_REF_N][EW_BANDS]; /* candidate band medians, centi-amps, 0 = none */
    uint16_t ref[EW_BANDS];            /* reference, valid when has_ref */
    uint8_t n_cand;
    uint8_t has_ref;
    uint8_t low;                       /* the last firing was far below the two reference candidates before it; a second one in a row is a loss, not an odd firing */
    uint8_t pad;
    float cal; /* sensor calibration factor (amps per sensor volt) the bands above are in, 0 = not known yet; never rescaled, a firing's bands are converted to it */
} ew_zone_rec_t;

typedef struct {
    float C;                 /* kiln ratio of that firing */
    float r[EW_MAX_ZONES];   /* zone ratios, 0 = none */
} ew_hist_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t body_len; /* bytes after this 12-byte header */
    uint32_t crc;      /* CRC32 of the body */
    /* body */
    uint32_t zone_hash[EW_MAX_ZONES]; /* per zone: its relays, thermocouple, current channels (not the configuration id: "save as" keeps the record); 0 = not set / zone absent */
    uint16_t n_post;   /* firings with a kiln ratio since the references (saturates) */
    uint8_t n_hist;    /* 0..EW_HIST, oldest first */
    uint8_t last_ok;   /* the last counted firing gave a kiln ratio */
    uint8_t missing;   /* zones with a reference, a sensor, and no ratio in the last counted firing */
    uint8_t dark;      /* zones without a reference whose relay was on with no current at all in the last firing */
    uint8_t stepped;   /* zones that fell to the own step level in one firing and have stayed there: the step stays shown (slow ageing never sets it) */
    uint8_t last_use;  /* ew_use_t of the most recent finished firing; 0 after a clear */
    ew_zone_rec_t zone[EW_MAX_ZONES];
    ew_hist_t hist[EW_HIST];
} ew_rec_t;

/* ---- sample memory (RAM only, never persisted) ---- */
/* One value per bin of `stride` consecutive arrivals (the bin mean, centi-amps). Full: neighbouring bins merge in pairs and the stride doubles, so the 64
 * values always cover the whole firing evenly in time (a slow drift keeps its shape) and noise only shrinks. */
typedef struct {
    uint16_t v[EW_BAND_SAMPLES]; /* bin means, oldest first */
    uint32_t acc;                /* sum of the arrivals of the bin under way */
    uint16_t acc_n;              /* ... and how many */
    uint16_t total;              /* arrivals (saturates) */
    uint16_t stride;             /* arrivals per bin (1, 2, 4, ...) */
    uint8_t n;                   /* complete bins stored */
    uint8_t pad;
} ew_band_t;

typedef struct {
    ew_rec_t rec;
    ew_band_t col[EW_MAX_ZONES][EW_BANDS];
    float cal_now[EW_MAX_ZONES]; /* the present sensor factor (the samples are in it), 0 = not known */
    uint8_t elig; /* zones that had a usable sensor at some time in this firing */
} element_watch_t;

void element_watch_init(element_watch_t *w);                         /* everything empty */
void element_watch_collect_clear(element_watch_t *w);                /* new firing: drop the samples */
void element_watch_clear_zone(element_watch_t *w, uint8_t zone);   /* one zone's reference, candidates and ratios start again; the others go on */
void element_watch_clear_record(element_watch_t *w);                 /* "Measure again" and a changed configuration: references and history gone, hash kept */
/* The zone's present sensor calibration factor. A changed factor changes the number, not the element: the stored bands keep the factor they were measured
 * with, and a firing's bands are converted to it. (Moving the stored bands instead loses digits: a factor 1000 times too small, corrected later, left a
 * healthy one-zone kiln at "stronger 35 percent".) Returns true when the factor changed (a firing under way holds a mix of both). */
bool element_watch_set_cal(element_watch_t *w, uint8_t zone, float cal);
void element_watch_mark_eligible(element_watch_t *w, uint8_t zone);
/* One on-current sample of a zone at its own temperature; false when it was outside the bands (not counted). */
bool element_watch_sample(element_watch_t *w, uint8_t zone, float temp_c, float amps);
/* End of a usable firing: forms the band medians, updates references / ratios / history. Returns true when the record changed; a firing that gave neither
 * a reference candidate nor a ratio (too short, no current) leaves it, and what is shown, as it was. */
bool element_watch_firing_end(element_watch_t *w);
/* Median of the band's bin means in amps, NAN when fewer than EW_MIN_N arrived. Exposed for the decimation test. */
float element_watch_band_median(const ew_band_t *b);
void element_watch_evaluate(const ew_rec_t *rec, ew_out_t *out);

/* Record header: seal fills magic, version, length and CRC; valid checks size, magic, version, length, CRC and the counters' ranges. */
void element_watch_seal(ew_rec_t *r);
bool element_watch_rec_valid(const ew_rec_t *r, size_t len);

#ifdef __cplusplus
}
#endif
#endif /* ELEMENT_WATCH_H */
