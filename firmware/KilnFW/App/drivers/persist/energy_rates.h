// energy_rates -- the electricity rate schedule record (ROADMAP row COST, package r1) and its pure logic.
//
// WHAT THIS IS. The kiln owner types their utility's rate schedule (price per kWh by month, day of week and
// time of day) once; the dashboard later multiplies it with the per-run energy buckets IN THE BROWSER, in the
// browser's local time, to show a firing cost estimate. The firmware only STORES and SERVES the schedule
// (energy_rates_cfg.c, http/energy_rates_http.c) and takes it through backup/restore. It never computes a cost
// and the schedule never influences control.
//
// RECORD (version 1)
//   currency      1 to 3 visible characters, UTF-8 (Basic Multilingual Plane only), default "$".
//   note          0 to 40 characters of free text (for example "SDG&E TOU-DR1, prices as of 2026-11-01").
//   default_price price per kWh in units of ENERGY_RATES_PRICE_UNIT (0.0001 currency; $0.4372 is 4372), 0..60000.
//                 0 means "not set": no cost is shown when it is the price that applies.
//   entries       0 to 24 of {months, days, start_min, end_min, price}:
//                   months     12-bit mask, bit 0 = January ... bit 11 = December, non-zero
//                   days       7-bit mask,  bit 0 = Monday  ... bit 6 = Sunday, non-zero
//                   start_min  0..1439 (minutes after local midnight), inclusive
//                   end_min    1..1440, exclusive, and greater than start_min (an entry never wraps midnight:
//                              enter an evening-to-morning band as two entries)
//                   price      1..60000, same unit as default_price
//
// MATCHING RULE (the browser implements the same rule; energy_rates_price_at() pins it). For a given local
// month (1..12), weekday (0 = Monday .. 6 = Sunday) and minute of day (0..1439), the FIRST entry in list order
// whose month bit, day bit and [start_min, end_min) window all match wins; if none matches, default_price
// applies. Overlaps are allowed (list order resolves them). Holidays are not modelled in version 1.
//
// An empty schedule (no entries, default_price 0, currency "$", note "") is valid and is the factory state.
//
// This file is pure C (no ESP-IDF, no I/O) so the host tests drive every rule directly.
#ifndef ENERGY_RATES_H
#define ENERGY_RATES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ENERGY_RATES_VERSION 1u
#define ENERGY_RATES_MAX_ENTRIES 24u
#define ENERGY_RATES_MAX_PRICE 60000u
#define ENERGY_RATES_PRICE_UNIT_TEXT "0.0001" /* currency units per price step, as served in "price_unit" */
#define ENERGY_RATES_CURRENCY_MAX_CHARS 3u
#define ENERGY_RATES_NOTE_MAX_CHARS 40u
/* BMP only (up to 3 UTF-8 bytes per character), so the stored text is at most 3 * chars bytes plus the NUL. */
#define ENERGY_RATES_CURRENCY_BYTES (ENERGY_RATES_CURRENCY_MAX_CHARS * 3u + 1u)
#define ENERGY_RATES_NOTE_BYTES (ENERGY_RATES_NOTE_MAX_CHARS * 3u + 1u)
#define ENERGY_RATES_MONTHS_ALL 0x0FFFu
#define ENERGY_RATES_DAYS_ALL 0x7Fu
#define ENERGY_RATES_ERR_MAX 96u /* capacity every error buffer here is written for */

typedef struct {
    uint16_t months;
    uint8_t days;
    uint8_t reserved; /* always 0 */
    uint16_t start_min;
    uint16_t end_min;
    uint16_t price;
} energy_rate_entry_t;

typedef struct {
    uint8_t count;
    uint16_t default_price;
    char currency[ENERGY_RATES_CURRENCY_BYTES];
    char note[ENERGY_RATES_NOTE_BYTES];
    energy_rate_entry_t entries[ENERGY_RATES_MAX_ENTRIES];
} energy_rates_t;

/* On-disk record (the pref_cfg_fs item; little-endian, explicit offsets, not a struct dump):
 *   [0] version  [1] count  [2..3] default_price  [4..13] currency  [14..134] note
 *   [135..374] 24 x {months u16, days u8, 0, start u16, end u16, price u16}  [375..378] CRC-32 of [0..374]. */
#define ENERGY_RATES_BLOB_BYTES 379u

/* Worst-case GET /api/rates body (24 entries at maximum digits, currency and note all \uXXXX escapes) is
 * 2112 bytes; the buffers below leave headroom. energy_rates_to_json() returns 0 rather than truncate. */
#define ENERGY_RATES_JSON_MAX 2560u
/* Largest accepted POST /api/rates form body: 24 entries of "eNN=" + five numbers (percent-encoded commas) is
 * about 37 bytes each (~890), plus currency (up to 9 bytes, 27 encoded), note (up to 120 bytes, 360 encoded) and
 * the numeric fields: about 1300 bytes. 2048 leaves headroom. */
#define ENERGY_RATES_BODY_MAX 2048u

/* Factory state: no entries, default_price 0, currency "$", empty note. */
void energy_rates_init_empty(energy_rates_t *r);

/* Strict whole-record validation (the rules above). On failure writes a plain message naming the first bad field
 * (and the entry index) into err (capacity err_cap, may be NULL) and returns false. */
bool energy_rates_validate(const energy_rates_t *r, char *err, size_t err_cap);

/* Text rules shared with the form parser and the backup importer: UTF-8 in the Basic Multilingual Plane, no
 * control characters (C0, DEL, C1), no surrogates, at most max_chars characters; require_visible additionally
 * demands at least one character and refuses space and no-break space (currency). */
bool energy_rates_text_valid(const char *s, size_t max_chars, bool require_visible);

/* The matching rule. month 1..12, weekday 0 (Monday)..6 (Sunday), minute 0..1439; any argument out of range, or
 * a NULL record, yields default_price (0 for NULL). Returns price in ENERGY_RATES_PRICE_UNIT steps; 0 = no price. */
uint16_t energy_rates_price_at(const energy_rates_t *r, unsigned month, unsigned weekday, unsigned minute);

/* Serialises a (validated) record into the on-disk layout; out must hold ENERGY_RATES_BLOB_BYTES. */
void energy_rates_encode(const energy_rates_t *r, uint8_t *out);
/* Decodes and validates an on-disk record: wrong length, wrong version, CRC mismatch, unterminated text or any
 * validation failure returns false and leaves *r ZEROED. Decodes in place into the caller's record (no large local: this runs on
 * the httpd task via the cfgfs validator); pass scratch, never a live record (energy_rates_cfg_start() decodes into scratch and copies under its spinlock). */
bool energy_rates_decode(const uint8_t *bytes, size_t len, energy_rates_t *r);

/* GET /api/rates JSON (shape in http/energy_rates_http.c). currency and note are escaped: " \ < > & ' and every
 * non-ASCII character become backslash escapes (\uXXXX). Returns the length written, or 0 when cap is too small. */
size_t energy_rates_to_json(const energy_rates_t *r, char *out, size_t cap);

/* Escapes one validated text value for use inside a JSON string (same rules as above). Returns false when it does
 * not fit or the text is not valid UTF-8 (out is then empty). */
bool energy_rates_json_escape(const char *s, char *out, size_t cap);

/* POST /api/rates body: urlencoded form
 *   currency=<text>&note=<text>&default_price=<0..60000>&n=<0..24>&e0=<months,days,start_min,end_min,price>&e1=...
 * Every field except the e<i> beyond n is required. All-or-nothing: on any problem returns false with a plain
 * message naming the first bad field and entry index; *out is zeroed on failure (nothing half-parsed). */
bool energy_rates_parse_form(const char *body, energy_rates_t *out, char *err, size_t err_cap);

#ifdef __cplusplus
}
#endif

#endif // ENERGY_RATES_H
