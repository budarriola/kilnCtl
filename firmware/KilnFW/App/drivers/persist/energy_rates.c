// energy_rates -- see energy_rates.h. Pure logic: validation, the price matching rule, the on-disk record,
// the GET JSON and the POST form parser. No ESP-IDF, no I/O.
#include "energy_rates.h"

#include <stdio.h>
#include <string.h>

#include "http_form.h"
#include "ota_image_crc.h"

/* ---- text ---- */

/* Decodes one BMP character at *p and advances. Returns the code point, or -1 for anything not allowed:
 * a control character (C0, DEL, C1), a malformed, overlong, 4-byte or surrogate sequence, U+FFFE/U+FFFF. */
static int next_cp(const unsigned char **pp)
{
    const unsigned char *p = *pp;
    unsigned c = p[0];
    int cp;
    if (c < 0x80u) {
        if (c < 0x20u || c == 0x7Fu) {
            return -1;
        }
        *pp = p + 1;
        return (int)c;
    }
    if (c >= 0xC2u && c <= 0xDFu) {
        if ((p[1] & 0xC0u) != 0x80u) {
            return -1;
        }
        cp = (int)(((c & 0x1Fu) << 6) | (p[1] & 0x3Fu));
        if (cp < 0xA0) {
            return -1; /* C1 controls U+0080..U+009F */
        }
        *pp = p + 2;
        return cp;
    }
    if (c >= 0xE0u && c <= 0xEFu) {
        if ((p[1] & 0xC0u) != 0x80u || (p[2] & 0xC0u) != 0x80u) {
            return -1;
        }
        cp = (int)(((c & 0x0Fu) << 12) | ((unsigned)(p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu));
        if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF) || cp == 0xFFFE || cp == 0xFFFF) {
            return -1;
        }
        *pp = p + 3;
        return cp;
    }
    return -1;
}

bool energy_rates_text_valid(const char *s, size_t max_chars, bool require_visible)
{
    if (s == NULL) {
        return false;
    }
    const unsigned char *p = (const unsigned char *)s;
    size_t n = 0;
    while (*p != 0) {
        int cp = next_cp(&p);
        if (cp < 0) {
            return false;
        }
        if (require_visible && (cp == 0x20 || cp == 0xA0)) {
            return false;
        }
        if (++n > max_chars) {
            return false;
        }
    }
    return !require_visible || n >= 1u;
}

bool energy_rates_json_escape(const char *s, char *out, size_t cap)
{
    static const char hex[] = "0123456789abcdef";
    if (cap == 0) {
        return false;
    }
    out[0] = '\0';
    const unsigned char *p = (const unsigned char *)s;
    size_t o = 0;
    while (*p != 0) {
        int cp = next_cp(&p);
        if (cp < 0) {
            out[0] = '\0';
            return false;
        }
        char tmp[8];
        size_t n;
        if (cp == '"' || cp == '\\') {
            tmp[0] = '\\';
            tmp[1] = (char)cp;
            n = 2;
        } else if (cp < 0x80 && cp != '<' && cp != '>' && cp != '&' && cp != '\'') {
            tmp[0] = (char)cp;
            n = 1;
        } else {
            tmp[0] = '\\';
            tmp[1] = 'u';
            tmp[2] = hex[(cp >> 12) & 0xF];
            tmp[3] = hex[(cp >> 8) & 0xF];
            tmp[4] = hex[(cp >> 4) & 0xF];
            tmp[5] = hex[cp & 0xF];
            n = 6;
        }
        if (o + n + 1 > cap) {
            out[0] = '\0';
            return false;
        }
        memcpy(out + o, tmp, n);
        o += n;
    }
    out[o] = '\0';
    return true;
}

/* ---- validation ---- */

static void set_err(char *err, size_t cap, const char *fmt, unsigned a, unsigned b)
{
    if (err != NULL && cap > 0) {
        snprintf(err, cap, fmt, a, b);
    }
}

/* One entry's range rules on wide values (so the form parser can check before narrowing). Returns true when ok. */
static bool entry_check(unsigned idx, uint32_t months, uint32_t days, uint32_t start, uint32_t end, uint32_t price,
                        char *err, size_t cap)
{
    if (months < 1u || months > ENERGY_RATES_MONTHS_ALL) {
        set_err(err, cap, "entries[%u].months must be 1 to 4095 (bit 0 = January)%.0u", idx, 0);
        return false;
    }
    if (days < 1u || days > ENERGY_RATES_DAYS_ALL) {
        set_err(err, cap, "entries[%u].days must be 1 to 127 (bit 0 = Monday)%.0u", idx, 0);
        return false;
    }
    if (start > 1439u) {
        set_err(err, cap, "entries[%u].start_min must be 0 to 1439%.0u", idx, 0);
        return false;
    }
    if (end < 1u || end > 1440u || end <= start) {
        set_err(err, cap, "entries[%u].end_min must be 1 to 1440 and greater than start_min%.0u", idx, 0);
        return false;
    }
    if (price < 1u || price > ENERGY_RATES_MAX_PRICE) {
        set_err(err, cap, "entries[%u].price must be 1 to 60000%.0u", idx, 0);
        return false;
    }
    return true;
}

void energy_rates_init_empty(energy_rates_t *r)
{
    memset(r, 0, sizeof(*r));
    r->currency[0] = '$';
}

bool energy_rates_validate(const energy_rates_t *r, char *err, size_t err_cap)
{
    if (r == NULL) {
        set_err(err, err_cap, "no record%.0u%.0u", 0, 0);
        return false;
    }
    if (memchr(r->currency, 0, sizeof(r->currency)) == NULL ||
        !energy_rates_text_valid(r->currency, ENERGY_RATES_CURRENCY_MAX_CHARS, true)) {
        set_err(err, err_cap, "currency must be 1 to 3 visible characters, no control characters%.0u%.0u", 0, 0);
        return false;
    }
    if (memchr(r->note, 0, sizeof(r->note)) == NULL ||
        !energy_rates_text_valid(r->note, ENERGY_RATES_NOTE_MAX_CHARS, false)) {
        set_err(err, err_cap, "note must be at most 40 characters, no control characters%.0u%.0u", 0, 0);
        return false;
    }
    if (r->default_price > ENERGY_RATES_MAX_PRICE) {
        set_err(err, err_cap, "default_price must be 0 to 60000%.0u%.0u", 0, 0);
        return false;
    }
    if (r->count > ENERGY_RATES_MAX_ENTRIES) {
        set_err(err, err_cap, "entries: at most 24 allowed (got %u)%.0u", r->count, 0);
        return false;
    }
    for (unsigned i = 0; i < r->count; i++) {
        const energy_rate_entry_t *e = &r->entries[i];
        if (!entry_check(i, e->months, e->days, e->start_min, e->end_min, e->price, err, err_cap)) {
            return false;
        }
    }
    return true;
}

/* ---- the matching rule ---- */

uint16_t energy_rates_price_at(const energy_rates_t *r, unsigned month, unsigned weekday, unsigned minute)
{
    if (r == NULL) {
        return 0;
    }
    if (month < 1u || month > 12u || weekday > 6u || minute > 1439u) {
        return r->default_price;
    }
    unsigned n = r->count > ENERGY_RATES_MAX_ENTRIES ? ENERGY_RATES_MAX_ENTRIES : r->count;
    for (unsigned i = 0; i < n; i++) {
        const energy_rate_entry_t *e = &r->entries[i];
        if (((e->months >> (month - 1u)) & 1u) && ((e->days >> weekday) & 1u) && minute >= e->start_min &&
            minute < e->end_min) {
            return e->price;
        }
    }
    return r->default_price;
}

/* ---- on-disk record ---- */

/* The shared CRC-32 the neighbouring cfg stores use (ota_image_crc32(): standard reflected CRC-32, known answer
 * 0xCBF43926), the value the PC-side mirror computes with zlib.crc32. No private CRC implementation lives here
 * (check_link_impl_isolation). */
static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    return ota_image_crc32(p, n);
}

static void put16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static unsigned get16(const uint8_t *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

#define OFF_CURRENCY 4u
#define OFF_NOTE (OFF_CURRENCY + ENERGY_RATES_CURRENCY_BYTES)
#define OFF_ENTRIES (OFF_NOTE + ENERGY_RATES_NOTE_BYTES)
#define ENTRY_BYTES 10u
#define OFF_CRC (OFF_ENTRIES + ENERGY_RATES_MAX_ENTRIES * ENTRY_BYTES)
_Static_assert(OFF_CRC + 4u == ENERGY_RATES_BLOB_BYTES, "energy rates blob layout");

void energy_rates_encode(const energy_rates_t *r, uint8_t *out)
{
    memset(out, 0, ENERGY_RATES_BLOB_BYTES);
    out[0] = (uint8_t)ENERGY_RATES_VERSION;
    out[1] = r->count;
    put16(out + 2, r->default_price);
    memcpy(out + OFF_CURRENCY, r->currency, ENERGY_RATES_CURRENCY_BYTES);
    memcpy(out + OFF_NOTE, r->note, ENERGY_RATES_NOTE_BYTES);
    for (unsigned i = 0; i < r->count && i < ENERGY_RATES_MAX_ENTRIES; i++) {
        uint8_t *p = out + OFF_ENTRIES + i * ENTRY_BYTES;
        put16(p, r->entries[i].months);
        p[2] = r->entries[i].days;
        p[3] = 0;
        put16(p + 4, r->entries[i].start_min);
        put16(p + 6, r->entries[i].end_min);
        put16(p + 8, r->entries[i].price);
    }
    uint32_t crc = crc32_of(out, OFF_CRC);
    out[OFF_CRC] = (uint8_t)(crc & 0xFFu);
    out[OFF_CRC + 1] = (uint8_t)((crc >> 8) & 0xFFu);
    out[OFF_CRC + 2] = (uint8_t)((crc >> 16) & 0xFFu);
    out[OFF_CRC + 3] = (uint8_t)((crc >> 24) & 0xFFu);
}

bool energy_rates_decode(const uint8_t *bytes, size_t len, energy_rates_t *r)
{
    if (r == NULL) {
        return false;
    }
    /* Decodes in place (no large local: this runs on the httpd stack via the cfgfs validator). The caller's record
     * is zeroed on failure and fully rewritten on success; callers pass scratch, never a live record. */
    memset(r, 0, sizeof(*r));
    if (bytes == NULL || len != ENERGY_RATES_BLOB_BYTES || bytes[0] != ENERGY_RATES_VERSION) {
        return false;
    }
    uint32_t want = (uint32_t)bytes[OFF_CRC] | ((uint32_t)bytes[OFF_CRC + 1] << 8) |
                    ((uint32_t)bytes[OFF_CRC + 2] << 16) | ((uint32_t)bytes[OFF_CRC + 3] << 24);
    if (crc32_of(bytes, OFF_CRC) != want) {
        return false;
    }
    if (bytes[1] > ENERGY_RATES_MAX_ENTRIES) {
        return false;
    }
    r->count = bytes[1];
    r->default_price = (uint16_t)get16(bytes + 2);
    memcpy(r->currency, bytes + OFF_CURRENCY, ENERGY_RATES_CURRENCY_BYTES);
    memcpy(r->note, bytes + OFF_NOTE, ENERGY_RATES_NOTE_BYTES);
    for (unsigned i = 0; i < r->count; i++) {
        const uint8_t *p = bytes + OFF_ENTRIES + i * ENTRY_BYTES;
        r->entries[i].months = (uint16_t)get16(p);
        r->entries[i].days = p[2];
        r->entries[i].start_min = (uint16_t)get16(p + 4);
        r->entries[i].end_min = (uint16_t)get16(p + 6);
        r->entries[i].price = (uint16_t)get16(p + 8);
    }
    if (!energy_rates_validate(r, NULL, 0)) {
        memset(r, 0, sizeof(*r));
        return false;
    }
    return true;
}

/* ---- GET JSON ---- */

size_t energy_rates_to_json(const energy_rates_t *r, char *out, size_t cap)
{
    if (r == NULL || out == NULL || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    static const char k_head[] = "{\"v\":1,\"currency\":\"";
    if (cap < sizeof(k_head)) {
        return 0;
    }
    size_t o = 0;
    memcpy(out, k_head, sizeof(k_head));
    o = sizeof(k_head) - 1u;
    /* currency and note are escaped straight into the output (no large locals: this runs on the httpd stack). */
    if (!energy_rates_json_escape(r->currency, out + o, cap - o)) {
        out[0] = '\0';
        return 0;
    }
    o += strlen(out + o);
    int n = snprintf(out + o, cap - o, "\",\"note\":\"");
    if (n < 0 || (size_t)n >= cap - o) {
        out[0] = '\0';
        return 0;
    }
    o += (size_t)n;
    if (!energy_rates_json_escape(r->note, out + o, cap - o)) {
        out[0] = '\0';
        return 0;
    }
    o += strlen(out + o);
    n = snprintf(out + o, cap - o, "\",\"default_price\":%u,\"entries\":[", (unsigned)r->default_price);
    if (n < 0 || (size_t)n >= cap - o) {
        out[0] = '\0';
        return 0;
    }
    o += (size_t)n;
    for (unsigned i = 0; i < r->count && i < ENERGY_RATES_MAX_ENTRIES; i++) {
        const energy_rate_entry_t *e = &r->entries[i];
        n = snprintf(out + o, cap - o, "%s{\"months\":%u,\"days\":%u,\"start_min\":%u,\"end_min\":%u,\"price\":%u}",
                     i == 0 ? "" : ",", (unsigned)e->months, (unsigned)e->days, (unsigned)e->start_min,
                     (unsigned)e->end_min, (unsigned)e->price);
        if (n < 0 || (size_t)n >= cap - o) {
            out[0] = '\0';
            return 0;
        }
        o += (size_t)n;
    }
    n = snprintf(out + o, cap - o, "],\"max_entries\":%u,\"price_unit\":%s}", (unsigned)ENERGY_RATES_MAX_ENTRIES,
                 ENERGY_RATES_PRICE_UNIT_TEXT);
    if (n < 0 || (size_t)n >= cap - o) {
        out[0] = '\0';
        return 0;
    }
    return o + (size_t)n;
}

/* ---- POST form ---- */

/* Strict unsigned decimal: digits only, 1 to 7 of them (no sign, no space). */
static bool parse_u32(const char *s, size_t n, uint32_t *out)
{
    if (n == 0 || n > 7) {
        return false;
    }
    uint32_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
        v = v * 10u + (uint32_t)(s[i] - '0');
    }
    *out = v;
    return true;
}

/* "a,b,c,d,e" -> five values. */
static bool parse_entry_text(const char *s, uint32_t v[5])
{
    for (int k = 0; k < 5; k++) {
        const char *end = strchr(s, ',');
        size_t n = end != NULL ? (size_t)(end - s) : strlen(s);
        if ((k < 4) != (end != NULL) || !parse_u32(s, n, &v[k])) {
            return false;
        }
        s += n + (end != NULL ? 1 : 0);
    }
    return true;
}

static bool parse_form_impl(const char *body, energy_rates_t *out, char *err, size_t err_cap)
{
    char num[48];
    uint32_t v[5];
    int len;

    memset(out, 0, sizeof(*out));
    len = http_form_find_field(body, "currency", out->currency, sizeof(out->currency));
    if (len == -1) {
        set_err(err, err_cap, "currency is required%.0u%.0u", 0, 0);
        return false;
    }
    if (len < 0 || !energy_rates_text_valid(out->currency, ENERGY_RATES_CURRENCY_MAX_CHARS, true)) {
        set_err(err, err_cap, "currency must be 1 to 3 visible characters, no control characters%.0u%.0u", 0, 0);
        return false;
    }
    len = http_form_find_field(body, "note", out->note, sizeof(out->note));
    if (len == -1) {
        set_err(err, err_cap, "note is required (may be empty)%.0u%.0u", 0, 0);
        return false;
    }
    if (len < 0 || !energy_rates_text_valid(out->note, ENERGY_RATES_NOTE_MAX_CHARS, false)) {
        set_err(err, err_cap, "note must be at most 40 characters, no control characters%.0u%.0u", 0, 0);
        return false;
    }
    len = http_form_find_field(body, "default_price", num, sizeof(num));
    if (len == -1) {
        set_err(err, err_cap, "default_price is required (0 to 60000)%.0u%.0u", 0, 0);
        return false;
    }
    if (len < 0 || !parse_u32(num, (size_t)len, &v[0]) || v[0] > ENERGY_RATES_MAX_PRICE) {
        set_err(err, err_cap, "default_price must be 0 to 60000%.0u%.0u", 0, 0);
        return false;
    }
    out->default_price = (uint16_t)v[0];
    len = http_form_find_field(body, "n", num, sizeof(num));
    if (len == -1) {
        set_err(err, err_cap, "n (the number of entries) is required%.0u%.0u", 0, 0);
        return false;
    }
    if (len < 0 || !parse_u32(num, (size_t)len, &v[0])) {
        set_err(err, err_cap, "n must be a number of entries, 0 to 24%.0u%.0u", 0, 0);
        return false;
    }
    if (v[0] > ENERGY_RATES_MAX_ENTRIES) {
        set_err(err, err_cap, "entries: at most 24 allowed (got %u)%.0u", (unsigned)v[0], 0);
        return false;
    }
    unsigned count = (unsigned)v[0];
    for (unsigned i = 0; i < count; i++) {
        char key[8];
        snprintf(key, sizeof(key), "e%u", i);
        len = http_form_find_field(body, key, num, sizeof(num));
        if (len == -1) {
            set_err(err, err_cap, "entries[%u] is missing (field e%u)", i, i);
            return false;
        }
        if (len < 0 || !parse_entry_text(num, v)) {
            set_err(err, err_cap, "entries[%u] must be five numbers months,days,start_min,end_min,price%.0u", i, 0);
            return false;
        }
        if (!entry_check(i, v[0], v[1], v[2], v[3], v[4], err, err_cap)) {
            return false;
        }
        out->entries[i].months = (uint16_t)v[0];
        out->entries[i].days = (uint8_t)v[1];
        out->entries[i].start_min = (uint16_t)v[2];
        out->entries[i].end_min = (uint16_t)v[3];
        out->entries[i].price = (uint16_t)v[4];
    }
    out->count = (uint8_t)count;
    return true;
}

/* Stack: this frame is about 160 bytes (num[48] and friends). Fine today; it matters if this path ever becomes the
 * httpd task worst case (the httpd stack is at its budget). */
bool energy_rates_parse_form(const char *body, energy_rates_t *out, char *err, size_t err_cap)
{
    if (body == NULL || out == NULL) {
        return false;
    }
    if (!parse_form_impl(body, out, err, err_cap)) {
        memset(out, 0, sizeof(*out)); /* nothing half-parsed survives a refusal */
        return false;
    }
    return true;
}
