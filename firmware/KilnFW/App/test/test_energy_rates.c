// Host tests for the electricity rate schedule (ROADMAP row COST, package r1): persist/energy_rates.c (pure: the
// record rules, the price matching rule, the on-disk record, the GET JSON, the POST form parser) and
// persist/energy_rates_cfg.c (the store: cfg file, version/CRC fallback, atomic save, refusals).
// Both .c files are #included so the static store state is reachable (same convention as test_tc_suspect_store.c);
// test_backup_import.c (same executable) uses their public symbols for the backup round trip.
#ifdef _WIN32
#include <direct.h>
#define ER_RMDIR(p) _rmdir(p)
#define ER_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define ER_RMDIR(p) rmdir(p)
#define ER_MKDIR(p) mkdir((p), 0755)
#endif

#include <stdio.h>
#include <string.h>

#include "test_common.h"

#include "esp_err.h"

#include "backup_json.h"
#include "cfg_fs.h"
#include "pref_cfg_fs.h"

#include "../drivers/persist/energy_rates.c"
#include "../drivers/persist/energy_rates_cfg.c"

#define ER_SCRATCH_BASE "cfg_fs_test_energy_rates"

static int s_er_writes;
static bool s_er_fail_write;

static esp_err_t er_write(const char *rel_path, const void *data, size_t len)
{
    s_er_writes++;
    if (s_er_fail_write) return ESP_FAIL;
    return cfg_fs_write_atomic(rel_path, data, len);
}

static void er_scratch_clean(void)
{
    static const char *const names[] = { ENERGY_RATES_FILE_PATH, ENERGY_RATES_FILE_PATH ".bad", "other_store.dat" };
    char path[600];
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(path, sizeof(path), "%s/.tmp/%s", ER_SCRATCH_BASE, names[i]);
        remove(path);
        snprintf(path, sizeof(path), "%s/%s", ER_SCRATCH_BASE, names[i]);
        remove(path);
    }
    snprintf(path, sizeof(path), "%s/.tmp", ER_SCRATCH_BASE);
    ER_RMDIR(path);
    ER_RMDIR(ER_SCRATCH_BASE);
}

static void er_mount_fresh(void)
{
    cfg_fs_deinit();
    er_scratch_clean();
    ER_MKDIR(ER_SCRATCH_BASE);
    pref_cfg_fs_reset_write_fn_for_test();
    TEST_CHECK(cfg_fs_init(ER_SCRATCH_BASE, NULL) == ESP_OK, "setup: the scratch cfg mounts");
    energy_rates_cfg_reset_for_test();
    pref_cfg_fs_clear_rev_unknown_for_test();
    s_er_writes = 0;
    s_er_fail_write = false;
    pref_cfg_fs_set_write_fn(er_write);
}

static void er_unmount(void)
{
    pref_cfg_fs_reset_write_fn_for_test();
    cfg_fs_deinit();
    er_scratch_clean();
    energy_rates_cfg_reset_for_test();
    pref_cfg_fs_clear_rev_unknown_for_test();
}

static bool s_er_reset;
static bool er_reset_refuses(void) { return s_er_reset; }

static void er_reboot(void)
{
    energy_rates_cfg_reset_for_test();
    (void)energy_rates_cfg_start();
}

/* A valid base record to mutate one field at a time. */
static void er_base(energy_rates_t *r)
{
    energy_rates_init_empty(r);
    r->default_price = 4372;
    r->count = 1;
    r->entries[0].months = 4095;
    r->entries[0].days = 127;
    r->entries[0].start_min = 960;
    r->entries[0].end_min = 1260;
    r->entries[0].price = 6150;
}

static bool er_valid(const energy_rates_t *r) { return energy_rates_validate(r, NULL, 0); }

static void er_full(energy_rates_t *r)
{
    energy_rates_init_empty(r);
    snprintf(r->note, sizeof(r->note), "SDG&E TOU-DR1, 2026-11-01");
    r->default_price = 1234;
    r->count = ENERGY_RATES_MAX_ENTRIES;
    for (unsigned i = 0; i < ENERGY_RATES_MAX_ENTRIES; i++) {
        r->entries[i].months = (uint16_t)(1u + i * 100u);
        r->entries[i].days = (uint8_t)(1u + (i % 127u));
        r->entries[i].start_min = (uint16_t)(i * 10u);
        r->entries[i].end_min = (uint16_t)(i * 10u + 5u + i);
        r->entries[i].price = (uint16_t)(100u + i * 7u);
    }
}

static bool er_same(const energy_rates_t *a, const energy_rates_t *b)
{
    if (a->count != b->count || a->default_price != b->default_price || strcmp(a->currency, b->currency) != 0 ||
        strcmp(a->note, b->note) != 0) {
        return false;
    }
    for (unsigned i = 0; i < a->count; i++) {
        if (a->entries[i].months != b->entries[i].months || a->entries[i].days != b->entries[i].days ||
            a->entries[i].start_min != b->entries[i].start_min || a->entries[i].end_min != b->entries[i].end_min ||
            a->entries[i].price != b->entries[i].price) {
            return false;
        }
    }
    return true;
}

static void test_er_default_state(void)
{
    TEST_SECTION("energy rates: default state");
    energy_rates_t r;
    energy_rates_init_empty(&r);
    TEST_CHECK(r.count == 0 && r.default_price == 0 && strcmp(r.currency, "$") == 0 && r.note[0] == '\0',
               "factory state: no entries, default 0, currency $, empty note");
    TEST_CHECK(er_valid(&r), "the empty schedule is valid");
    TEST_CHECK(energy_rates_price_at(&r, 6, 2, 600) == 0, "an empty schedule prices nothing (0 = not set)");
    energy_rates_t g;
    memset(&g, 0x5A, sizeof(g));
    energy_rates_cfg_reset_for_test();
    energy_rates_cfg_get(&g);
    TEST_CHECK(er_same(&g, &r), "before start the store answers the empty schedule");
    char js[ENERGY_RATES_JSON_MAX];
    size_t n = energy_rates_to_json(&r, js, sizeof(js));
    TEST_CHECK(n > 0 && strstr(js, "\"entries\":[]") != NULL && strstr(js, "\"default_price\":0") != NULL &&
                   strstr(js, "\"currency\":\"$\"") != NULL,
               "the empty schedule serialises with an empty entries array");
}

static void test_er_validation_boundaries(void)
{
    TEST_SECTION("energy rates: boundary validation of every field");
    energy_rates_t r;
    char err[ENERGY_RATES_ERR_MAX];
    er_base(&r);
    TEST_CHECK(er_valid(&r), "base record is valid");

    er_base(&r); r.entries[0].months = 0;
    TEST_CHECK(!energy_rates_validate(&r, err, sizeof(err)) && strstr(err, "entries[0].months") != NULL, "months 0 refused, named");
    er_base(&r); r.entries[0].months = 1;
    TEST_CHECK(er_valid(&r), "months 1 (January only) ok");
    er_base(&r); r.entries[0].months = 4096;
    TEST_CHECK(!er_valid(&r), "months 4096 (bit 12) refused");
    er_base(&r); r.entries[0].days = 0;
    TEST_CHECK(!energy_rates_validate(&r, err, sizeof(err)) && strstr(err, "entries[0].days") != NULL, "days 0 refused, named");
    er_base(&r); r.entries[0].days = 128;
    TEST_CHECK(!er_valid(&r), "days 128 (bit 7) refused");
    er_base(&r); r.entries[0].days = 127;
    TEST_CHECK(er_valid(&r), "days 127 ok");

    er_base(&r); r.entries[0].start_min = 1439; r.entries[0].end_min = 1440;
    TEST_CHECK(er_valid(&r), "start 1439 / end 1440 (the last minute) ok");
    er_base(&r); r.entries[0].start_min = 0; r.entries[0].end_min = 1;
    TEST_CHECK(er_valid(&r), "start 0 / end 1 ok");
    er_base(&r); r.entries[0].start_min = 1440; r.entries[0].end_min = 1440;
    TEST_CHECK(!energy_rates_validate(&r, err, sizeof(err)) && strstr(err, "entries[0].start_min") != NULL, "start 1440 refused, named");
    er_base(&r); r.entries[0].end_min = 1441;
    TEST_CHECK(!er_valid(&r), "end 1441 refused");
    er_base(&r); r.entries[0].end_min = 0; r.entries[0].start_min = 0;
    TEST_CHECK(!er_valid(&r), "end 0 refused");
    er_base(&r); r.entries[0].start_min = 600; r.entries[0].end_min = 600;
    TEST_CHECK(!energy_rates_validate(&r, err, sizeof(err)) && strstr(err, "entries[0].end_min") != NULL, "end == start refused, named");
    er_base(&r); r.entries[0].start_min = 600; r.entries[0].end_min = 599;
    TEST_CHECK(!er_valid(&r), "end < start (a wrap past midnight) refused");

    er_base(&r); r.entries[0].price = 0;
    TEST_CHECK(!energy_rates_validate(&r, err, sizeof(err)) && strstr(err, "entries[0].price") != NULL, "entry price 0 refused, named");
    er_base(&r); r.entries[0].price = 1;
    TEST_CHECK(er_valid(&r), "entry price 1 ok");
    er_base(&r); r.entries[0].price = 60000;
    TEST_CHECK(er_valid(&r), "entry price 60000 ok");
    er_base(&r); r.entries[0].price = 60001;
    TEST_CHECK(!er_valid(&r), "entry price 60001 refused");
    er_base(&r); r.default_price = 0;
    TEST_CHECK(er_valid(&r), "default price 0 (not set) ok");
    er_base(&r); r.default_price = 60000;
    TEST_CHECK(er_valid(&r), "default price 60000 ok");
    er_base(&r); r.default_price = 60001;
    TEST_CHECK(!energy_rates_validate(&r, err, sizeof(err)) && strstr(err, "default_price") != NULL, "default price 60001 refused, named");

    er_full(&r);
    TEST_CHECK(er_valid(&r), "24 entries ok");
    r.count = 25;
    TEST_CHECK(!energy_rates_validate(&r, err, sizeof(err)) && strstr(err, "at most 24") != NULL, "25 entries refused");
    er_full(&r); r.entries[17].price = 0;
    TEST_CHECK(!energy_rates_validate(&r, err, sizeof(err)) && strstr(err, "entries[17].price") != NULL, "the first bad entry's index is named");

    er_base(&r); strcpy(r.currency, "\x01");
    TEST_CHECK(!er_valid(&r), "currency with a control character refused");
    er_base(&r); strcpy(r.currency, "\x7f");
    TEST_CHECK(!er_valid(&r), "currency DEL refused");
    er_base(&r); strcpy(r.currency, "A\nB");
    TEST_CHECK(!er_valid(&r), "currency with a newline refused");
    er_base(&r); r.currency[0] = '\0';
    TEST_CHECK(!energy_rates_validate(&r, err, sizeof(err)) && strstr(err, "currency") != NULL, "empty currency refused, named");
    er_base(&r); strcpy(r.currency, " ");
    TEST_CHECK(!er_valid(&r), "a blank currency refused (not visible)");
    er_base(&r); strcpy(r.currency, "ABCD");
    TEST_CHECK(!er_valid(&r), "4 characters refused");
    er_base(&r); strcpy(r.currency, "CHF");
    TEST_CHECK(er_valid(&r), "3 characters ok");
    er_base(&r); strcpy(r.currency, "\xE2\x82\xAC");
    TEST_CHECK(er_valid(&r), "a euro sign ok (UTF-8)");
    er_base(&r); strcpy(r.currency, "\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC");
    TEST_CHECK(er_valid(&r), "3 three-byte characters fill the buffer and are ok");
    er_base(&r); strcpy(r.currency, "\xC3");
    TEST_CHECK(!er_valid(&r), "a truncated UTF-8 sequence refused");
    er_base(&r); strcpy(r.currency, "\xF0\x9F\x92\xA9");
    TEST_CHECK(!er_valid(&r), "a 4-byte (non-BMP) character refused");
    er_base(&r); strcpy(r.currency, "\xED\xA0\x80");
    TEST_CHECK(!er_valid(&r), "an encoded surrogate refused");
    er_base(&r); strcpy(r.currency, "\xC0\xA0");
    TEST_CHECK(!er_valid(&r), "an overlong encoding refused");
    er_base(&r); strcpy(r.currency, "\xC2\x85");
    TEST_CHECK(!er_valid(&r), "a C1 control character refused");
    er_base(&r); memset(r.currency, 'x', sizeof(r.currency));
    TEST_CHECK(!er_valid(&r), "an unterminated currency buffer refused");

    er_base(&r); memset(r.note, 'n', 40); r.note[40] = '\0';
    TEST_CHECK(er_valid(&r), "a 40-character note ok");
    er_base(&r); memset(r.note, 'n', 41); r.note[41] = '\0';
    TEST_CHECK(!energy_rates_validate(&r, err, sizeof(err)) && strstr(err, "note") != NULL, "a 41-character note refused, named");
    er_base(&r); for (int i = 0; i < 40; i++) memcpy(r.note + i * 3, "\xE2\x82\xAC", 3);
    r.note[120] = '\0';
    TEST_CHECK(er_valid(&r), "a 40-character three-byte note fills the buffer and is ok");
    er_base(&r); strcpy(r.note, "line\none");
    TEST_CHECK(!er_valid(&r), "a note with a control character refused");
    er_base(&r); memset(r.note, 'n', sizeof(r.note));
    TEST_CHECK(!er_valid(&r), "an unterminated note buffer refused");
    er_base(&r); r.note[0] = '\0';
    TEST_CHECK(er_valid(&r), "an empty note ok");
}

static void test_er_price_at(void)
{
    TEST_SECTION("energy rates: price_at -- first match wins, default, masks, minute edges");
    energy_rates_t r;
    energy_rates_init_empty(&r);
    r.default_price = 1000;
    r.count = 2;
    r.entries[0] = (energy_rate_entry_t){ .months = 4095, .days = 127, .start_min = 600, .end_min = 900, .price = 2000 };
    r.entries[1] = (energy_rate_entry_t){ .months = 4095, .days = 127, .start_min = 0, .end_min = 1440, .price = 3000 };
    TEST_CHECK(energy_rates_price_at(&r, 6, 2, 700) == 2000, "the first of two overlapping entries wins");
    TEST_CHECK(energy_rates_price_at(&r, 6, 2, 100) == 3000, "outside the first, the second (all-day) entry applies");
    /* order matters: swap them and the all-day entry shadows the window */
    energy_rate_entry_t t = r.entries[0]; r.entries[0] = r.entries[1]; r.entries[1] = t;
    TEST_CHECK(energy_rates_price_at(&r, 6, 2, 700) == 3000, "list order resolves the overlap (swapped: all-day wins)");

    energy_rates_init_empty(&r);
    r.default_price = 777;
    r.count = 1;
    r.entries[0] = (energy_rate_entry_t){ .months = 1u << 5, .days = 1u << 0, .start_min = 100, .end_min = 200, .price = 5000 };
    TEST_CHECK(energy_rates_price_at(&r, 6, 0, 150) == 5000, "June (month 6 -> bit 5), Monday (weekday 0 -> bit 0): match");
    TEST_CHECK(energy_rates_price_at(&r, 5, 0, 150) == 777, "May does not match a June-only entry: default");
    TEST_CHECK(energy_rates_price_at(&r, 7, 0, 150) == 777, "July does not match a June-only entry: default");
    TEST_CHECK(energy_rates_price_at(&r, 6, 1, 150) == 777, "Tuesday does not match a Monday-only entry: default");
    TEST_CHECK(energy_rates_price_at(&r, 6, 6, 150) == 777, "Sunday does not match a Monday-only entry: default");
    r.entries[0].months = 1u << 0;
    TEST_CHECK(energy_rates_price_at(&r, 1, 0, 150) == 5000, "month 1 is bit 0 (January)");
    r.entries[0].months = 1u << 11;
    TEST_CHECK(energy_rates_price_at(&r, 12, 0, 150) == 5000 && energy_rates_price_at(&r, 11, 0, 150) == 777,
               "month 12 is bit 11 (December)");
    r.entries[0].months = 4095;
    r.entries[0].days = 1u << 6;
    TEST_CHECK(energy_rates_price_at(&r, 6, 6, 150) == 5000, "weekday 6 (Sunday) is bit 6");
    TEST_CHECK(energy_rates_price_at(&r, 6, 0, 150) == 777, "Monday does not match a Sunday-only entry");
    r.entries[0].days = 1u << 0;
    TEST_CHECK(energy_rates_price_at(&r, 6, 0, 150) == 5000 && energy_rates_price_at(&r, 6, 6, 150) == 777,
               "weekday 0 (Monday) is bit 0, not Sunday");
    r.entries[0].days = 127;
    TEST_CHECK(energy_rates_price_at(&r, 6, 3, 99) == 777, "the minute before start: default");
    TEST_CHECK(energy_rates_price_at(&r, 6, 3, 100) == 5000, "start is inclusive");
    TEST_CHECK(energy_rates_price_at(&r, 6, 3, 199) == 5000, "the last minute inside");
    TEST_CHECK(energy_rates_price_at(&r, 6, 3, 200) == 777, "end is exclusive");
    r.entries[0].start_min = 1380; r.entries[0].end_min = 1440;
    TEST_CHECK(energy_rates_price_at(&r, 6, 3, 1439) == 5000, "minute 1439 is inside an entry ending at 1440");
    TEST_CHECK(energy_rates_price_at(&r, 6, 3, 1380) == 5000, "1380 inclusive");
    TEST_CHECK(energy_rates_price_at(&r, 0, 3, 1400) == 777 && energy_rates_price_at(&r, 13, 3, 1400) == 777 &&
                   energy_rates_price_at(&r, 6, 7, 1400) == 777 && energy_rates_price_at(&r, 6, 3, 1440) == 777,
               "out-of-range month, weekday or minute answers the default");
    TEST_CHECK(energy_rates_price_at(NULL, 6, 3, 1400) == 0, "a NULL record prices nothing");
}

/* SDG&E TOU-DR1 shaped table. Prices in 0.0001 units. */
#define SUPER_OFF 2000u
#define OFF_PEAK 3500u
#define ON_PEAK 6150u
#define DEFAULT_P 4000u
static void er_tou(energy_rates_t *r)
{
    energy_rates_init_empty(r);
    r->default_price = DEFAULT_P;
    snprintf(r->note, sizeof(r->note), "SDG&E TOU-DR1 shaped");
    const uint8_t wk = 0x1F, we = 0x60; /* Monday..Friday, Saturday+Sunday */
    const energy_rate_entry_t e[] = {
        { 4095, wk, 0, 0, 360, SUPER_OFF },        { 4095, wk, 0, 600, 840, SUPER_OFF },
        { 4095, wk, 0, 360, 600, OFF_PEAK },       { 4095, wk, 0, 840, 960, OFF_PEAK },
        { 4095, wk, 0, 1260, 1440, OFF_PEAK },     { 4095, wk, 0, 960, 1260, ON_PEAK },
        { 4095, we, 0, 0, 840, SUPER_OFF },        { 4095, we, 0, 840, 960, OFF_PEAK },
        { 4095, we, 0, 1260, 1440, OFF_PEAK },     { 4095, we, 0, 960, 1260, ON_PEAK },
    };
    r->count = (uint8_t)(sizeof(e) / sizeof(e[0]));
    memcpy(r->entries, e, sizeof(e));
}

static void test_er_tou_table(void)
{
    TEST_SECTION("energy rates: TOU-DR1 shaped table spot checks");
    energy_rates_t r;
    er_tou(&r);
    TEST_CHECK(er_valid(&r), "the TOU table validates");
    TEST_CHECK(energy_rates_price_at(&r, 3, 0, 0) == SUPER_OFF, "Monday 00:00 super off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 3, 0, 359) == SUPER_OFF, "Monday 05:59 super off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 3, 0, 360) == OFF_PEAK, "Monday 06:00 off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 3, 4, 599) == OFF_PEAK, "Friday 09:59 off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 3, 4, 600) == SUPER_OFF, "Friday 10:00 super off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 9, 2, 839) == SUPER_OFF, "Wednesday 13:59 super off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 9, 2, 840) == OFF_PEAK, "Wednesday 14:00 off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 9, 2, 959) == OFF_PEAK, "Wednesday 15:59 off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 9, 2, 960) == ON_PEAK, "Wednesday 16:00 on-peak");
    TEST_CHECK(energy_rates_price_at(&r, 9, 2, 1259) == ON_PEAK, "Wednesday 20:59 on-peak");
    TEST_CHECK(energy_rates_price_at(&r, 9, 2, 1260) == OFF_PEAK, "Wednesday 21:00 off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 9, 2, 1439) == OFF_PEAK, "Wednesday 23:59 off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 9, 5, 0) == SUPER_OFF, "Saturday 00:00 super off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 9, 5, 500) == SUPER_OFF, "Saturday 08:20 super off-peak (weekday would be off-peak)");
    TEST_CHECK(energy_rates_price_at(&r, 9, 6, 839) == SUPER_OFF, "Sunday 13:59 super off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 9, 6, 840) == OFF_PEAK, "Sunday 14:00 off-peak");
    TEST_CHECK(energy_rates_price_at(&r, 9, 6, 1000) == ON_PEAK, "Sunday 16:40 on-peak");
    TEST_CHECK(energy_rates_price_at(&r, 9, 6, 1300) == OFF_PEAK, "Sunday 21:40 off-peak");
}

static void test_er_blob(void)
{
    TEST_SECTION("energy rates: on-disk record round trip, version and CRC");
    energy_rates_t r, d;
    er_full(&r);
    uint8_t blob[ENERGY_RATES_BLOB_BYTES];
    energy_rates_encode(&r, blob);
    memset(&d, 0, sizeof(d));
    TEST_CHECK(energy_rates_decode(blob, sizeof(blob), &d) && er_same(&r, &d), "a full 24-entry table round-trips");
    uint8_t bad[ENERGY_RATES_BLOB_BYTES];
    memcpy(bad, blob, sizeof(bad)); bad[0] = 2;
    TEST_CHECK(!energy_rates_decode(bad, sizeof(bad), &d), "a wrong version is refused");
    memcpy(bad, blob, sizeof(bad)); bad[20] ^= 0x01;
    TEST_CHECK(!energy_rates_decode(bad, sizeof(bad), &d), "a flipped payload bit fails the CRC");
    memcpy(bad, blob, sizeof(bad)); bad[sizeof(bad) - 1] ^= 0x80;
    TEST_CHECK(!energy_rates_decode(bad, sizeof(bad), &d), "a flipped CRC bit fails");
    TEST_CHECK(!energy_rates_decode(blob, sizeof(blob) - 1, &d) && !energy_rates_decode(blob, sizeof(blob) + 1, &d),
               "a wrong length is refused");
    /* a record with a valid CRC but a bad field is still refused (validation, not just the checksum) */
    energy_rates_t badr = r;
    badr.entries[3].price = 0;
    energy_rates_encode(&badr, bad);
    TEST_CHECK(!energy_rates_decode(bad, sizeof(bad), &d), "a CRC-correct record that fails validation is refused");
    {
        energy_rates_t z;
        memset(&z, 0, sizeof(z));
        TEST_CHECK(memcmp(&d, &z, sizeof(z)) == 0, "a failed decode leaves *r zeroed (decodes in place)");
        memcpy(&d, &r, sizeof(d));
        uint8_t shorter[10] = { 0 };
        TEST_CHECK(!energy_rates_decode(shorter, sizeof(shorter), &d) && memcmp(&d, &z, sizeof(z)) == 0,
                   "a wrong-length refusal also zeroes *r");
    }
    energy_rates_t e0;
    energy_rates_init_empty(&e0);
    energy_rates_encode(&e0, bad);
    TEST_CHECK(energy_rates_decode(bad, sizeof(bad), &d) && er_same(&e0, &d), "the empty schedule round-trips");
    TEST_CHECK(energy_rates_cfg_file_validate(blob, sizeof(blob)) && !energy_rates_cfg_file_validate(blob, 10),
               "the cfgfs validator agrees");
}

static void test_er_store(void)
{
    TEST_SECTION("energy rates store: save, reboot, fallbacks, refusals");
    er_mount_fresh();
    energy_rates_t r, g;
    /* before start() the rejected-file refusal is unknown: a save is refused and writes nothing */
    energy_rates_t pre;
    er_base(&pre);
    TEST_CHECK(energy_rates_cfg_set(&pre) == ESP_ERR_INVALID_STATE && s_er_writes == 0, "set before start is refused, no write");
    {
        uint8_t chk0[4 + ENERGY_RATES_BLOB_BYTES];
        size_t l0 = 0;
        TEST_CHECK(cfg_fs_read(ENERGY_RATES_FILE_PATH, chk0, sizeof(chk0), &l0) != ESP_OK, "and no file was created");
    }
    TEST_CHECK(energy_rates_cfg_start() == ESP_OK, "start with no file");
    TEST_CHECK(energy_rates_cfg_start() == ESP_OK, "a second start is a no-op");
    energy_rates_cfg_get(&g);
    energy_rates_init_empty(&r);
    TEST_CHECK(er_same(&g, &r), "no file: the empty schedule");

    er_full(&r);
    TEST_CHECK(energy_rates_cfg_set(&r) == ESP_OK && s_er_writes == 1, "a full 24-entry table saves in one write");
    energy_rates_cfg_get(&g);
    TEST_CHECK(er_same(&g, &r), "the live copy is the saved one");
    {   /* a second start() touches nothing: delete the file under it, the live schedule must stay */
        char sp[600];
        snprintf(sp, sizeof(sp), "%s/%s", ER_SCRATCH_BASE, ENERGY_RATES_FILE_PATH);
        remove(sp);
        TEST_CHECK(energy_rates_cfg_start() == ESP_OK, "a second start returns ok");
        energy_rates_cfg_get(&g);
        TEST_CHECK(er_same(&g, &r), "and a second start leaves the live schedule untouched");
        TEST_CHECK(energy_rates_cfg_set(&r) == ESP_OK, "the file is written again (rev continues)");
    }
    er_reboot();
    energy_rates_cfg_get(&g);
    TEST_CHECK(er_same(&g, &r), "after a power cycle the table is loaded from the file");

    energy_rates_t r2;
    er_tou(&r2);
    TEST_CHECK(energy_rates_cfg_set(&r2) == ESP_OK, "a second save (rev 2)");
    er_reboot();
    energy_rates_cfg_get(&g);
    TEST_CHECK(er_same(&g, &r2), "the latest save wins after a reboot");

    /* refusals leave live and stored unchanged */
    energy_rates_t badr = r;
    badr.entries[0].end_min = badr.entries[0].start_min;
    int w = s_er_writes;
    TEST_CHECK(energy_rates_cfg_set(&badr) == ESP_ERR_INVALID_ARG && s_er_writes == w, "an invalid record is refused before any write");
    energy_rates_cfg_get(&g);
    TEST_CHECK(er_same(&g, &r2), "and the live schedule is unchanged");
    s_er_fail_write = true;
    TEST_CHECK(energy_rates_cfg_set(&r) != ESP_OK, "a failed write is reported");
    energy_rates_cfg_get(&g);
    TEST_CHECK(er_same(&g, &r2), "a failed write leaves the live schedule unchanged");
    s_er_fail_write = false;
    er_reboot();
    energy_rates_cfg_get(&g);
    TEST_CHECK(er_same(&g, &r2), "and the stored one too (atomic write)");

    /* version / CRC mismatch falls back to empty without touching other records */
    uint8_t other[8] = { 1, 0, 0, 0, 0xDE, 0xAD, 0xBE, 0xEF };
    TEST_CHECK(cfg_fs_write_atomic("other_store.dat", other, sizeof(other)) == ESP_OK, "an unrelated record exists");
    uint8_t file[4 + ENERGY_RATES_BLOB_BYTES];
    file[0] = 9; file[1] = file[2] = file[3] = 0;
    energy_rates_encode(&r2, file + 4);
    file[4 + 2] ^= 0x01; /* CRC mismatch */
    TEST_CHECK(cfg_fs_write_atomic(ENERGY_RATES_FILE_PATH, file, sizeof(file)) == ESP_OK, "plant a CRC-damaged file");
    er_reboot();
    energy_rates_cfg_get(&g);
    energy_rates_init_empty(&r);
    TEST_CHECK(er_same(&g, &r), "a CRC mismatch falls back to the empty schedule");
    energy_rates_encode(&r2, file + 4);
    file[4] = 7; /* version mismatch (CRC no longer matches either, so also re-seal it) */
    TEST_CHECK(cfg_fs_write_atomic(ENERGY_RATES_FILE_PATH, file, sizeof(file)) == ESP_OK, "plant a wrong-version file");
    er_reboot();
    energy_rates_cfg_get(&g);
    TEST_CHECK(er_same(&g, &r), "a version mismatch falls back to the empty schedule");
    uint8_t chk[16];
    size_t chk_len = 0;
    TEST_CHECK(cfg_fs_read("other_store.dat", chk, sizeof(chk), &chk_len) == ESP_OK && chk_len == sizeof(other) &&
                   memcmp(chk, other, sizeof(other)) == 0,
               "the unrelated record is untouched");
    /* a present but rejected file is NOT overwritten: .bad copy, saves refused (409 store-unreadable), listed
     * degraded, exactly as the neighbouring cfg-only stores; boot and price_at keep working (empty schedule) */
    uint8_t bad_copy[4 + ENERGY_RATES_BLOB_BYTES];
    size_t bad_len = 0;
    TEST_CHECK(cfg_fs_read(ENERGY_RATES_FILE_PATH ".bad", bad_copy, sizeof(bad_copy), &bad_len) == ESP_OK &&
                   bad_len == sizeof(file) && memcmp(bad_copy, file, sizeof(file)) == 0,
               "the rejected file is kept as a .bad copy");
    TEST_CHECK(pref_cfg_fs_rev_unknown(ENERGY_RATES_FILE_PATH) && cfg_fs_degraded_is(ENERGY_RATES_FILE_PATH),
               "the store is rev-unknown and listed degraded");
    TEST_CHECK(energy_rates_price_at(&g, 6, 2, 700) == 0, "price_at answers from the empty schedule (price 0)");
    w = s_er_writes;
    TEST_CHECK(energy_rates_cfg_set(&r2) == ESP_ERR_INVALID_STATE && s_er_writes == w,
               "saving over a rejected file is refused, no write");
    uint8_t still[4 + ENERGY_RATES_BLOB_BYTES];
    size_t still_len = 0;
    TEST_CHECK(cfg_fs_read(ENERGY_RATES_FILE_PATH, still, sizeof(still), &still_len) == ESP_OK &&
                   still_len == sizeof(file) && memcmp(still, file, sizeof(file)) == 0,
               "and the rejected file itself is untouched");
    /* the operator's recovery, the same as for the neighbours: POST /api/cfgfs/discard_rejected, then a save works */
    TEST_CHECK(pref_cfg_fs_discard_rejected(ENERGY_RATES_FILE_PATH) == ESP_OK, "discard_rejected removes the file");
    /* no reboot: the discard itself clears the rejected state */
    TEST_CHECK(!pref_cfg_fs_rev_unknown(ENERGY_RATES_FILE_PATH) && !cfg_fs_degraded_is(ENERGY_RATES_FILE_PATH),
               "right after the discard (no restart) the store is healthy");
    TEST_CHECK(energy_rates_cfg_set(&r2) == ESP_OK, "a good save now works");
    er_reboot();
    energy_rates_cfg_get(&g);
    TEST_CHECK(er_same(&g, &r2), "and it loads");

    /* a factory reset in flight refuses the write, live and stored unchanged */
    s_er_reset = true;
    pref_cfg_fs_set_reset_refuse_hook(er_reset_refuses);
    w = s_er_writes;
    energy_rates_t r3;
    er_full(&r3);
    TEST_CHECK(energy_rates_cfg_set(&r3) == ESP_ERR_INVALID_STATE && s_er_writes == w, "a reset in flight: refused, no write");
    energy_rates_cfg_get(&g);
    TEST_CHECK(er_same(&g, &r2), "and the live schedule is unchanged");
    s_er_reset = false;
    TEST_CHECK(energy_rates_cfg_set(&r3) == ESP_OK, "after the reset mark clears the save works");
    pref_cfg_fs_set_reset_refuse_hook(NULL);

    /* an unreadable file at start (I/O error): saves are refused, the file is not overwritten blind */
    char dpath[600];
    snprintf(dpath, sizeof(dpath), "%s/%s", ER_SCRATCH_BASE, ENERGY_RATES_FILE_PATH);
    remove(dpath);
    ER_MKDIR(dpath); /* opening a directory as the file fails with something other than NOT_FOUND */
    energy_rates_cfg_reset_for_test();
    TEST_CHECK(energy_rates_cfg_start() != ESP_OK, "an unreadable file is reported by start");
    energy_rates_cfg_get(&g);
    energy_rates_init_empty(&r);
    TEST_CHECK(er_same(&g, &r), "and the empty schedule stands");
    TEST_CHECK(energy_rates_cfg_set(&r3) == ESP_ERR_INVALID_STATE, "a save is refused while the file's state is unknown");
    TEST_CHECK(cfg_fs_degraded_is(ENERGY_RATES_FILE_PATH), "an unreadable file is listed degraded");
    ER_RMDIR(dpath);
    er_unmount();
}

static void test_er_json(void)
{
    TEST_SECTION("energy rates: GET JSON escaping, validity and worst-case size");
    energy_rates_t r;
    char js[ENERGY_RATES_JSON_MAX], jerr[80];
    er_base(&r);
    strcpy(r.currency, "\"\\");
    snprintf(r.note, sizeof(r.note), "a\"b\\c</d>&'\xE2\x82\xAC\xC3\xA9");
    size_t n = energy_rates_to_json(&r, js, sizeof(js));
    TEST_CHECK(n > 0 && strlen(js) == n, "formats, length returned");
    TEST_CHECK(strstr(js, "\"currency\":\"\\\"\\\\\"") != NULL, "currency: quote and backslash escaped");
    TEST_CHECK(strstr(js, "\"note\":\"a\\\"b\\\\c\\u003c/d\\u003e\\u0026\\u0027\\u20ac\\u00e9\"") != NULL,
               "note: quote, backslash, <, >, &, ' and non-ASCII escaped");
    for (size_t i = 0; i < n; i++) {
        TEST_CHECK((unsigned char)js[i] < 0x80u && (unsigned char)js[i] >= 0x20u, "output is plain printable ASCII");
        if ((unsigned char)js[i] >= 0x80u) break;
    }
    TEST_CHECK(backup_json_validate_document(js, jerr, sizeof(jerr)), "the JSON is valid");
    TEST_CHECK(strstr(js, "\"v\":1,") == js + 1 && strstr(js, "\"max_entries\":24,\"price_unit\":0.0001}") != NULL &&
                   strstr(js, "{\"months\":4095,\"days\":127,\"start_min\":960,\"end_min\":1260,\"price\":6150}") != NULL,
               "documented shape and field order");

    /* worst case: every escape at maximum width and 24 entries of maximum digits */
    er_full(&r);
    memcpy(r.currency, "\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC", 10);
    for (int i = 0; i < 40; i++) memcpy(r.note + i * 3, "\xE2\x82\xAC", 3);
    r.note[120] = '\0';
    for (unsigned i = 0; i < 24; i++) {
        r.entries[i].months = 4095; r.entries[i].days = 127; r.entries[i].start_min = 1000 + i;
        r.entries[i].end_min = 1440; r.entries[i].price = 60000;
    }
    r.default_price = 60000;
    n = energy_rates_to_json(&r, js, sizeof(js));
    printf("   worst-case GET body: %u bytes, buffer %u bytes\n", (unsigned)n, (unsigned)sizeof(js));
    TEST_CHECK(n == 2112 && n + 1 <= sizeof(js), "worst case fits ENERGY_RATES_JSON_MAX with headroom");
    TEST_CHECK(backup_json_validate_document(js, jerr, sizeof(jerr)), "the worst-case JSON is valid");
    char small[100];
    TEST_CHECK(energy_rates_to_json(&r, small, sizeof(small)) == 0, "a too-small buffer yields 0, never a truncated body");
    char esc[6];
    TEST_CHECK(!energy_rates_json_escape("\xE2\x82\xAC", esc, sizeof(esc)) && esc[0] == '\0', "escape that does not fit fails clean");
    TEST_CHECK(!energy_rates_json_escape("\x01", esc, sizeof(esc)), "escape refuses a control character");
}

static bool er_form(const char *body, energy_rates_t *out, char *err)
{
    return energy_rates_parse_form(body, out, err, ENERGY_RATES_ERR_MAX);
}

static void test_er_form(void)
{
    TEST_SECTION("energy rates: POST form parser, all-or-nothing, named errors");
    energy_rates_t r;
    char err[ENERGY_RATES_ERR_MAX];
    TEST_CHECK(er_form("currency=%24&note=SDG%26E+TOU&default_price=4372&n=2&e0=4095%2C127%2C960%2C1260%2C6150&e1=4095,127,0,960,3000", &r, err),
               "a valid body parses");
    TEST_CHECK(r.count == 2 && r.default_price == 4372 && strcmp(r.currency, "$") == 0 && strcmp(r.note, "SDG&E TOU") == 0 &&
                   r.entries[0].price == 6150 && r.entries[1].end_min == 960 && r.entries[0].months == 4095,
               "fields decoded");
    TEST_CHECK(er_form("currency=%E2%82%AC&note=&default_price=0&n=0", &r, err) && r.count == 0 && r.note[0] == '\0' &&
                   strcmp(r.currency, "\xE2\x82\xAC") == 0,
               "an empty schedule with a UTF-8 currency and an empty note parses");
    TEST_CHECK(!er_form("note=&default_price=0&n=0", &r, err) && strstr(err, "currency") != NULL, "missing currency named");
    TEST_CHECK(!er_form("currency=%24&default_price=0&n=0", &r, err) && strstr(err, "note") != NULL, "missing note named");
    TEST_CHECK(!er_form("currency=%24&note=&n=0", &r, err) && strstr(err, "default_price") != NULL, "missing default_price named");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0", &r, err) && strstr(err, "n ") != NULL, "missing n named");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=60001&n=0", &r, err) && strstr(err, "default_price") != NULL, "default_price 60001 refused");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=-1&n=0", &r, err), "a signed number refused");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=1.5&n=0", &r, err), "a decimal refused");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=&n=0", &r, err), "an empty number refused");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0&n=25", &r, err) && strstr(err, "at most 24") != NULL, "n=25 refused");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0&n=1", &r, err) && strstr(err, "entries[0]") != NULL, "an entry missing is named");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0&n=1&e0=1,2,3,4", &r, err) && strstr(err, "entries[0]") != NULL, "four numbers refused");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0&n=1&e0=1,2,3,4,5,6", &r, err) && strstr(err, "entries[0]") != NULL, "six numbers refused");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0&n=1&e0=1,2,x,4,5", &r, err) && strstr(err, "entries[0]") != NULL, "a non-number refused");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0&n=2&e0=1,1,0,10,5&e1=0,1,0,10,5", &r, err) && strstr(err, "entries[1].months") != NULL,
               "months 0 in the second entry: index and field named");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0&n=1&e0=1,0,0,10,5", &r, err) && strstr(err, "entries[0].days") != NULL, "days 0");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0&n=1&e0=1,1,1440,1440,5", &r, err) && strstr(err, "entries[0].start_min") != NULL, "start 1440");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0&n=1&e0=1,1,10,10,5", &r, err) && strstr(err, "entries[0].end_min") != NULL, "end == start");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0&n=1&e0=1,1,0,10,60001", &r, err) && strstr(err, "entries[0].price") != NULL, "price 60001");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0&n=1&e0=1,1,0,10,0", &r, err) && strstr(err, "entries[0].price") != NULL, "price 0");
    TEST_CHECK(!er_form("currency=%24&note=&default_price=0&n=1&e0=70000,1,0,10,5", &r, err) && strstr(err, "entries[0].months") != NULL, "a value past 16 bits is refused, not truncated");
    TEST_CHECK(!er_form("currency=%01&note=&default_price=0&n=0", &r, err) && strstr(err, "currency") != NULL, "a control character in currency refused");
    TEST_CHECK(!er_form("currency=ABCD&note=&default_price=0&n=0", &r, err), "a 4-character currency refused");
    TEST_CHECK(!er_form("currency=%24&note=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa&default_price=0&n=0", &r, err) && strstr(err, "note") != NULL,
               "a 41-character note refused");
    TEST_CHECK(!er_form("currency=%24&note=a%0Ab&default_price=0&n=0", &r, err) && strstr(err, "note") != NULL, "a newline in the note refused");
    TEST_CHECK(!er_form("currency=%24&note=%00&default_price=0&n=0", &r, err), "an encoded NUL refused");
    TEST_CHECK(r.count == 0 && r.currency[0] == '\0', "a refusal leaves the output zeroed, nothing half-parsed");

    /* worst-case body size: 24 entries of maximum digits, encoded commas, a 40-character three-byte note */
    char body[ENERGY_RATES_BODY_MAX + 1];
    size_t o = (size_t)snprintf(body, sizeof(body), "currency=%%E2%%82%%AC%%E2%%82%%AC%%E2%%82%%AC&note=");
    for (int i = 0; i < 40; i++) o += (size_t)snprintf(body + o, sizeof(body) - o, "%%E2%%82%%AC");
    o += (size_t)snprintf(body + o, sizeof(body) - o, "&default_price=60000&n=24");
    for (int i = 0; i < 24; i++) {
        o += (size_t)snprintf(body + o, sizeof(body) - o, "&e%d=4095%%2C127%%2C1439%%2C1440%%2C60000", i);
    }
    printf("   worst-case POST body: %u bytes, limit %u\n", (unsigned)o, (unsigned)ENERGY_RATES_BODY_MAX);
    TEST_CHECK(o < ENERGY_RATES_BODY_MAX, "the worst-case body is below the limit");
    TEST_CHECK(er_form(body, &r, err) && r.count == 24 && strlen(r.note) == 120, "and it parses");
}

void run_test_energy_rates(void)
{
    test_er_default_state();
    test_er_validation_boundaries();
    test_er_price_at();
    test_er_tou_table();
    test_er_blob();
    test_er_store();
    test_er_json();
    test_er_form();
}
