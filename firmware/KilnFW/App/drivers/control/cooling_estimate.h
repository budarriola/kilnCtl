/* cooling_estimate -- how fast the kiln is cooling and when the hottest reading will be below the safe opening temperature (COOLING package, owner 2026-12-26).
 *
 * PURE: no ESP-IDF, no locks, no I/O, no clock. The caller (cooling_service.c) feeds ONE sample about every minute and reads the
 * answer; the host tests feed the real cooldown of the owner's kiln (firing of 2026-12-26) and synthetic ones.
 *
 * The model. A kiln does not cool with one time constant: the rate relative to the excess over ambient (E = T - ambient) falls as
 * the kiln cools (the real one: 0.246 per hour at 910 C, 0.195 per hour at 330 C). The estimator therefore uses
 *     dE/dt = -k(E) * E,   k(E) = k_now * (1 - c + c * E / E_now)
 * where k_now is MEASURED on the last 20 minutes (a least-squares line, so a lid opened during the cooling or a kiln with another
 * size is followed within 20 minutes) and c is the shape, fitted on the 20-minute rates of the cooldown so far (6 h at most) once at
 * least 60 minutes and 15 percent of E_now of spread exist, otherwise the stored shape of this kiln's last complete cooldown, otherwise
 * 0.2. Nothing is hard-coded to one kiln; the numbers above are only the defaults of c.
 *
 * Rules (each pinned by a host test): the series is cleared and no time is stated while any heating relay is on, while the reading rises
 * more than 1.5 C above the lowest of the last 10 minutes in TWO samples in a row (a restart), and while no reading is valid; a restart
 * simply begins a new series. The hottest valid reading counts: every valid zone and the safety thermocouple J7 when it may serve as a
 * witness. Fewer than 10 minutes of series: MEASURING. A rate under 0.5 C per hour: MEASURING (no time).
 *
 * THE RULE. State 3 ("the kiln reads ..., below your safe opening temperature") has to be EARNED. It is allowed only when every sensor that counts (every
 * zone with a thermocouple in zones_config, and J7 while it is a usable witness) was itself seen, believed and unflagged, at or above the limit, during a run
 * this estimator watched, and was then followed down to below the limit without a loss of COOLING_GAP_S (60 min) or more. Anything that breaks that chain
 * means no state 3 for that cooling: a controller restart (RAM only), a run that began with the sensor already low (cold test run to 40 or 80 C, a sensor
 * that fell out before the start), a gap of 60 min without a valid reading of that sensor, a sensor that never read the limit (a zone that stayed cold in
 * a very uneven firing), a flag, a changed zone configuration. The only other way is the witness rule: two or more valid readings (zones and J7) that agree
 * (the smallest excess at least 50 percent of the largest, or within 30 C). With neither, a lone reading below the limit gets no banner at all and
 * disagreeing readings are sensor 1. State 3 also needs 3 samples in a row (3 minutes) below the limit, stays until the reading is 2 C above the limit
 * (release band), no sensor flag and no missing zone. It is a statement about the reading; a person must still check (the page says so).
 * The flag `sensor`:
 *   1  a thermocouple reading is not trustworthy. The REFERENCE RULE, per sensor slot (every configured zone and J7): R = max(R * exp(-0.6 per hour *
 *      dt), reading - ambient), updated on every sample that has a reading, also DURING a run (the executor or the kiln log hands the snapshot over),
 *      never cleared by a run start, a gap, a lost sensor or a change of the mask. No kiln cools faster than 0.6 per hour near the top (the real one: 0.25),
 *      so a reading whose excess is under 0.6 R while R > max(60 C, limit minus ambient) is not a kiln (a lid opened early does this too): a fallen-out or
 *      shorted thermocouple, or one that slips. Checked per zone, not on the maximum. The flag is cleared when that reading is back at 80 percent of the
 *      slow envelope S = max(S * exp(-0.1 per hour * dt), excess), or when S is below the limit and the flag is 12 h old. Frozen: a hot reading that does
 *      not move for 30 minutes is flag 1 as well.
 *   2  an expected zone (`zone_expect`, not the zones that happen to be valid) has no valid reading, or J7 was the hottest reading at the end and is lost.
 *      No time, no state 3. A banner that is not state 3 ends when the working sensors have been below the limit for 48 h.
 * What one thermocouple cannot see: a slow drift under about 1.3 percent of the excess a minute at the default limit (200 F: state 3 at 417 C true at 1.1, 445 C at 1.2, 1.3 is caught; up to 1.5 at other limits and up to 2 on a very slow kiln, k 0.05: 1.2 gives 838 C, 1.3 gives 552 C, 1.5 gives 306 C; the randomized test's excuse is the same)
 * and a slip to 60 percent of the true excess (140 C true); and a thermocouple that slipped before a restart and reads plausible numbers on EVERY sensor.
 * Kilns that really cool faster than 0.6 per hour (a small test kiln, a fan-cooled kiln, a lid propped open) raise a false flag 1 after about
 * 0.5 / (k - 0.6) hours (k 0.8: 2.5 h): that only withholds the time and, because the flag also breaks the chain, the sentence for that cooling.
 * While `sensor` is not 0 the state is at most MEASURING. A one-thermocouple kiln: the only zone is also the only sensor; the same rules apply.
 */
#ifndef COOLING_ESTIMATE_H
#define COOLING_ESTIMATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Minutes of history kept (one sample a minute): 24 h. 2 bytes a sample. */
#define COOLING_RING_SAMPLES 1440u
/* State 3 (reading below the limit) needs this many samples in a row below the limit, and stays until the reading is COOLING_SAFE_BAND_C above it. */
#define COOLING_SAFE_SAMPLES 3u
#define COOLING_SAFE_BAND_C 2.0f
/* The reference rule (flag 1): see the header. Excess R decays at COOLING_REF_K_PER_H, flag when excess < COOLING_REF_FRAC * R while R > COOLING_REF_MIN_C;
 * the slow envelope S decays at COOLING_SLOW_K_PER_H; cleared at COOLING_CLEAR_FRAC * S. */
#define COOLING_REF_K_PER_H 0.6f
#define COOLING_REF_FRAC 0.6f
#define COOLING_REF_MIN_C 60.0f
#define COOLING_SLOW_K_PER_H 0.1f
#define COOLING_CLEAR_FRAC 0.8f
/* A sensor without a valid reading for this long loses its chain; a flag set by the fall is released by the envelope not before COOLING_FLAG_MIN_S;
 * a banner that is not state 3 ends after COOLING_LOW_HOLD_S below the limit. */
#define COOLING_GAP_S 3600u
#define COOLING_FLAG_MIN_S (12u * 3600u)
#define COOLING_LOW_HOLD_S (48u * 3600u)
/* Sensor slots: zones 0..7 and J7 (slot 8). After a restart without a seen run, two readings must agree: the smallest excess at least COOLING_AGREE_FRAC
 * of the largest, or within COOLING_AGREE_C. */
#define COOLING_SLOTS 9u
#define COOLING_AGREE_FRAC 0.5f
#define COOLING_AGREE_C 30.0f
/* Zones that can be tracked (bit z of a mask) and the bit of the safety thermocouple J7 in the 16-bit validity mask. */
#define COOLING_MAX_ZONES 8
#define COOLING_J7_BIT 0x100u
/* Samples before a time is stated. */
#define COOLING_MIN_SAMPLES 10u
/* Window of the rate and k_now. */
#define COOLING_RATE_WINDOW 20u
/* A rise of this much above the lowest of the last COOLING_RISE_LOOKBACK samples restarts the series. */
#define COOLING_RISE_C 1.5f
#define COOLING_RISE_LOOKBACK 10u
/* The banner/state stays after the kiln is below the safe temperature for this long. */
#define COOLING_SAFE_HOLD_S (12u * 3600u)
/* Longest time an estimate is stated for. */
#define COOLING_ETA_MAX_S (7u * 24u * 3600u)

typedef enum {
    COOLING_NONE = 0,      /* no banner: no run ended, a relay is on, the reading rises, or no valid reading */
    COOLING_MEASURING = 1, /* first minutes of a cooldown: no time yet */
    COOLING_COOLING = 2,   /* rate and time known */
    COOLING_SAFE = 3,      /* the hottest reading is below the safe opening temperature (a statement about the reading, not about the kiln) */
} cooling_state_t;

/* Where the cooling-length estimate of the progress bar came from (the "about" mark is shown for anything but MEASURED). */
typedef enum {
    COOLING_SRC_DEFAULT = 0,
    COOLING_SRC_MODEL = 1,    /* the zones' stored heating models */
    COOLING_SRC_MEASURED = 2, /* this kiln's last complete cooldown */
} cooling_src_t;

/* Two numbers of k(E) = a + b * E per hour, from a complete cooldown. Small enough to store. */
typedef struct {
    float a_per_h;   /* k at E = 0 */
    float b_per_h_c; /* change of k per degree of E */
    uint8_t src;     /* cooling_src_t */
} cooling_model_t;

typedef struct {
    int16_t dc[COOLING_RING_SAMPLES]; /* deci-degrees C, circular */
    uint32_t total;                   /* samples since the series started */
    bool latched;                     /* a run ended (or a cooldown was seen after a restart): the banner may show */
    bool run_prev;
    bool blocked;                     /* the last sample had a relay on / was rising: no time stated */
    uint8_t clean;                    /* consecutive clean samples since blocked */
    uint32_t safe_since_s;            /* now_s (|1) when "safe" was first reached while latched, 0 = not yet */
    uint16_t prev_mask;               /* validity mask of the last valid sample: bits 0..7 zones, COOLING_J7_BIT; a change starts a new series */
    uint8_t expect;                   /* zones with a thermocouple in zones_config (bit z): all of them must read */
    bool miss;                        /* an expected zone has no valid reading now, or J7 was the hottest and is lost */
    bool j7_hot_last;                 /* J7 was the hottest reading at the last valid sample */
    bool j7_usable;                   /* J7 was a usable witness at the last sample */
    bool fall_flag;                   /* sensor flag 1 (any counted slot flagged) */
    uint16_t chain;                   /* slots whose chain is alive (see THE RULE) */
    uint16_t hot_mask;                /* slots whose last reading was at or above the limit */
    uint16_t seen_mask;               /* slots with a valid reading since the start (seen_s is valid) */
    uint16_t counts;                  /* slots that count in the last sample: expected zones, J7 while usable */
    bool cfg_have;                    /* cfg_sig and expect are valid */
    uint32_t cfg_sig;                 /* zone configuration signature of the last sample */
    uint32_t low_since_s;             /* now_s (|1) when the working sensors went below the limit while latched, 0 = not */
    uint32_t seen_s[COOLING_SLOTS];   /* now_s of the last valid reading per slot */
    uint32_t flag_s[COOLING_SLOTS];   /* now_s when the slot was flagged */
    bool agree;                       /* the valid readings of the last sample agree (see COOLING_AGREE_*) */
    uint8_t n_read;                   /* valid readings (zones + J7) of the last sample */
    uint16_t flag_mask;               /* slots whose reading is under COOLING_REF_FRAC of its reference (bit 8 = J7) */
    bool ref_t;                       /* ref_s is valid */
    uint32_t ref_s;                   /* now_s of the last reference update */
    float ref_c[COOLING_SLOTS];       /* R per slot: reference excess over ambient */
    float slow_c[COOLING_SLOTS];      /* S per slot: slow envelope */
    bool rise_pend;                   /* one sample above the rise limit seen; two in a row restart the series */
    bool hard_block;                  /* the last sample had no reading, a heating relay on, or a run: nothing at all to say */
    bool safe_on;                     /* 3 samples below the limit seen and not yet released */
    uint8_t below_n;                  /* consecutive samples below the limit (3 = safe) */
    float last_hot_c;                 /* newest hottest reading, kept in every state (0 = none yet) */
    bool model_ready;                 /* a complete cooldown was fitted and not yet taken */
    cooling_model_t model;
    bool was_hot;                     /* the series started above the safe temperature */
    float peak_c;                     /* hottest value of the series */
} cooling_est_t;

typedef struct {
    cooling_state_t state;
    bool rate_valid;
    float rate_c_per_h;  /* cooling rate now, positive when falling */
    bool eta_valid;
    uint32_t eta_s;      /* seconds until the hottest zone is below safe_c, rounded as cooling_round_eta_s() */
    float hot_c;         /* the hottest valid reading, last sample; also in state NONE (the last one seen, 0 = none yet) */
    uint8_t sensor;      /* 0 fine, 1 a reading is not trustworthy (fell under its reference, frozen, or no earned chain and readings that disagree), 2 a sensor is missing */
    float safe_c;
} cooling_info_t;

void cooling_est_reset(cooling_est_t *e);

/* The readings of one sample: zone z is valid when bit z of zone_mask is set (zone_c[z] then holds its reading); J7 counts when j7_ok
 * (the caller passes thermo_j7_witness_usable() && ok && not held). */
typedef struct {
    uint8_t zone_mask;
    uint8_t zone_expect; /* zones with a thermocouple in zones_config (bit z), valid or not */
    uint32_t cfg_sig;    /* a signature of that configuration (zone count and thermocouple masks): a change breaks every chain */
    float zone_c[COOLING_MAX_ZONES];
    bool j7_ok;
    float j7_c;
} cooling_in_t;

/* One sample (about every 60 s). run_active: a firing or autotune is running now (no readings are needed then). relay_on: a relay a
 * heating zone owns is on, or the relay state is unreadable. now_s: any monotonic seconds counter. */
void cooling_est_sample_in(cooling_est_t *e, bool run_active, const cooling_in_t *in, bool relay_on, float safe_c, float ambient_c,
                           uint32_t now_s);
/* The same for a kiln with one sensor (host tests, simple callers): valid=false: no valid reading. */
void cooling_est_sample(cooling_est_t *e, bool run_active, bool valid, float hottest_c, bool relay_on, float safe_c,
                        float ambient_c, uint32_t now_s);

/* The answer. `prior`: the stored model of this kiln (or NULL) for the shape while the history is short. ambient_c: 5..45. */
void cooling_est_get(const cooling_est_t *e, float safe_c, float ambient_c, const cooling_model_t *prior, cooling_info_t *out);

/* After a complete cooldown (hot start, the series reached below safe, at least 150 C of spread and 120 minutes): true once, with the
 * fitted model. */
bool cooling_est_take_model(cooling_est_t *e, cooling_model_t *out);

/* Seconds the kiln needs from from_c down to to_c on this model (0 when already below), COOLING_ETA_MAX_S at most. */
uint32_t cooling_model_duration_s(const cooling_model_t *m, float from_c, float to_c, float ambient_c);

/* The model the stored heating time constants give (tau_s of the zones, median, 0 = unknown) and the default. */
void cooling_model_from_tau(float tau_s, cooling_model_t *out);
void cooling_model_default(cooling_model_t *out);
/* The default scaled by the entered kiln volume in liters (0 = not entered: the plain default). Rule at its definition. */
void cooling_model_default_for_volume(float volume_l, cooling_model_t *out);
bool cooling_model_valid(const cooling_model_t *m);

/* The hottest VALID zone reading of n (ok[i] false = lost thermocouple, ignored). false when none is valid. */
bool cooling_hottest(const float *temp_c, const bool *ok, size_t n, float *out_c);

/* Honest rounding: under 10 min to the minute (at least 1), under 60 min to 5 min, from 60 min to 10 min. */
uint32_t cooling_round_eta_s(uint32_t eta_s);

/* ---- The report: what the web page, the LCD banner and /api/status read ------------------------------------------------------
 * info: the live answer. src/tbl_s: the length of a whole cooldown to the safe temperature from the peaks in COOLING_TBL_FROM_C on the
 * best model there is (measured > the zones' heating models > default), for the progress bar before the cooling has begun. */
#define COOLING_TBL_N 5
extern const float COOLING_TBL_FROM_C[COOLING_TBL_N];

typedef struct {
    cooling_info_t info;
    uint8_t src; /* cooling_src_t of the model behind tbl_s */
    uint32_t tbl_s[COOLING_TBL_N];
} cooling_report_t;

/* kiln_model: the stored measured model or NULL; tau_median_s: the zones' heating time constant (0 = unknown). */
void cooling_report_make(const cooling_est_t *e, const cooling_model_t *kiln_model, float tau_median_s, float volume_l, float safe_c,
                         float ambient_c, cooling_report_t *out);

/* `"cooling":{...}` (with the leading comma) into buf; returns the length, 0 when it does not fit. Worst case COOLING_JSON_MAX. */
#define COOLING_JSON_MAX 240u
size_t cooling_report_json(const cooling_report_t *r, char *buf, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* COOLING_ESTIMATE_H */
