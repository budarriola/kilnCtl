// Host test for App/drivers/hw/MAX31856.c's HAL Phase 1b migration
// (docs/HW_ABSTRACTION.md): MAX31856.c no longer talks to
// esp_spi_owner.c's spi_owner_t directly, it goes through
// interface/hal_spi.h, whose host backend is
// firmware/hwAbstraction/host/fake_spi.c -- same convention as
// test_ft6336u.c did for the hal_i2c migration.
//
// Coverage:
//   1. MAX31856_bus_init()/MAX31856_init() bring up a bus/device through
//      hal_spi_bus_init()/hal_spi_device_attach() (fake_spi records both).
//   2. MAX31856_read()'s one-transaction CJTH..SR burst read, scripted with
//      REALISTIC (not idealized/all-zero) MAX31856 register bytes taken
//      straight from test_max31856_codec.c's own known-good vectors
//      (0x19,0x00 -> CJ +25.0 degC; 0x3E,0x80,0x00 -> TC +1000.0 degC), and
//      the decoded MAX31856Reading fields this produces.
//   3. The CS/transfer sequence fake_spi recorded: exactly one POLLING
//      transfer per read (MAX31856_read_burst uses hal_spi_transfer_polling(),
//      never the queued hal_spi_transfer()), addressed at 0x0A (CJTH, bit 7
//      clear = read), 7 bytes out (1 address + 6 data) and 7 bytes of rx
//      space -- AND fake_spi's recorded cs_pin equals the channel's own
//      cs_gpio, for EVERY channel on the bus (opus review, 2026-09-06: the
//      software-CS branch was briefly landed with dev_cfg.cs_pin =
//      HAL_CS_NONE, silently dropping bit-banged CS on all reads -- a
//      transfer log with no CS assertion still "succeeds" and a scripted rx
//      response still decodes to a plausible-looking temperature, so this
//      case must be checked explicitly, not inferred from decode success).
//   4. Negative test: this file's own build step corrupts the device attach
//      config (cs_pin -> HAL_CS_NONE, reproducing the real regression this
//      test exists to catch), confirms the CS assertions below go RED, then
//      restores the original and confirms git diff is clean for that hunk.
#include <math.h>
#include <stdio.h>
#include <string.h>

int g_test_failures = 0;
int g_test_count = 0;

#include "test_common.h"

#include "MAX31856.h"
#include "fake_spi.h"
#include "control/thermo_channel_read.h"
#include "control/tc_reading_hold.h"
#include "control/thermo_combine.h"
#include "common/uart_task_ids.h"
#include "persist/zones_thermo_mask.h"

#define EXACT 0.0

static void reset_all(void)
{
    fake_spi_reset_all();
}

// Attaches channel `i` (into caller-owned, still-live storage `ch`) at a
// distinct cs_gpio (10+i), scripts one valid CJTH..SR burst response, reads
// it, and asserts both the decode AND the CS/transfer sequence fake_spi
// recorded for that specific channel.
static void check_channel(MAX31856BusClass *bus, MAX31856Class *ch, uint8_t i)
{
    int cs_gpio = 10 + (int)i;
    char msg[160];

    TEST_CHECK(MAX31856_init(ch, bus, i, cs_gpio, /*fault_gpio=*/-1) == ESP_OK,
               "MAX31856_init attaches this channel through hal_spi_device_attach");
    TEST_CHECK(ch->dev_attached, "dev_attached set on successful attach");

    uint8_t scripted[7] = { 0x00, 0x19, 0x00, 0x3E, 0x80, 0x00, 0x00 };
    TEST_CHECK(fake_spi_script_rx(&ch->dev, scripted, sizeof(scripted)) == HAL_OK,
               "script the CJTH..SR burst response");

    size_t before = fake_spi_transfer_count();
    MAX31856Reading reading;
    esp_err_t read_err = MAX31856_read(ch, &reading);
    TEST_CHECK(read_err == ESP_OK, "MAX31856_read succeeds");
    TEST_CHECK(!reading.spi_failed, "spi_failed is false on a successful transfer");
    TEST_CHECK_NEAR(reading.cj_temperature_c, 25.0, EXACT, "cj_temperature_c decodes correctly");
    TEST_CHECK_NEAR(reading.tc_temperature_c, 1000.0, EXACT, "tc_temperature_c decodes correctly");

    TEST_CHECK(fake_spi_transfer_count() == before + 1, "exactly one SPI transfer was issued for this read");
    const fake_spi_transfer_record_t *rec = fake_spi_transfer(before);
    TEST_CHECK(rec != NULL, "the transfer record exists");
    if (rec) {
        TEST_CHECK(rec->kind == FAKE_SPI_XFER_POLLING, "used hal_spi_transfer_polling(), not hal_spi_transfer()");
        TEST_CHECK(rec->tx_len == 7, "tx_len is 1 address byte + 6 burst bytes");
        TEST_CHECK(rec->rx_len == 7, "rx_len matches tx_len (full-duplex burst)");
        TEST_CHECK(rec->tx[0] == MAX31856_REG_CJTH, "address byte is CJTH (0x0A), read bit clear");
        snprintf(msg, sizeof(msg),
                 "ch%u: fake_spi recorded cs_pin=%d, must equal this channel's own cs_gpio=%d "
                 "(a dropped CS bit-bangs no chip select at all -- every read would silently "
                 "clock against whichever device happens to be selected, or none)",
                 (unsigned)i, rec->cs_pin, cs_gpio);
        TEST_CHECK(rec->cs_pin == cs_gpio, msg);
    }
}


// ---- AUDIT_THERMOCOUPLE MED-1 --------------------------------------------

static bool s_drdy_asserted;
static bool test_drdy_provider(uint8_t channel, bool *out_asserted, void *ctx)
{
    (void)channel; (void)ctx;
    *out_asserted = s_drdy_asserted;
    return true;
}

static MAX31856Reading good_reading(void)
{
    MAX31856Reading r;
    memset(&r, 0, sizeof(r));
    r.tc_temperature_c = 500.0f;
    r.cj_temperature_c = 25.0f;
    r.continuous = true;
    r.age_ms = 100u;
    return r;
}

static void test_reading_ok_staleness(void)
{
    MAX31856Reading r = good_reading();
    TEST_CHECK(thermo_reading_ok(&r), "fresh continuous reading is ok");
    r.age_ms = MAX31856_CONTROL_MAX_AGE_MS;
    TEST_CHECK(thermo_reading_ok(&r), "age exactly at the control bound is still ok");
    r.age_ms = MAX31856_CONTROL_MAX_AGE_MS + 1u;
    TEST_CHECK(!thermo_reading_ok(&r), "continuous reading older than the bound is NOT ok (frozen part)");
    r.age_ms = MAX31856_READING_AGE_UNKNOWN;
    TEST_CHECK(!thermo_reading_ok(&r), "continuous reading with no good conversion yet is NOT ok");
    r.continuous = false;
    TEST_CHECK(!thermo_reading_ok(&r), "ZR-14: UNKNOWN age is NOT ok even when not continuous");
    r.age_ms = MAX31856_CONTROL_MAX_AGE_MS + 5000u;
    TEST_CHECK(thermo_reading_ok(&r), "a normally-off/one-shot channel with a real age is not judged by how old");
    r = good_reading(); r.fault_status = 0x80u;
    TEST_CHECK(!thermo_reading_ok(&r), "ZR-15: CJRANGE fault bit with a finite temperature is NOT ok");
    r = good_reading(); r.spi_failed = true;
    TEST_CHECK(!thermo_reading_ok(&r), "spi_failed is not ok");
    r = good_reading(); r.tc_temperature_c = NAN;
    TEST_CHECK(!thermo_reading_ok(&r), "NaN is not ok");
    r = good_reading(); r.fault_status = THERMO_FAULT_OPEN;
    TEST_CHECK(!thermo_reading_ok(&r), "OPEN fault is not ok");
}

/* ---- A2: virtual J7 channel (ZONE_SENSOR_RELAY_FLEX_PLAN) ---- */
static thermo_j7_sample_t s_j7;
static bool s_j7_provider_result = true;
static bool j7_test_provider(thermo_j7_sample_t *out)
{
    if (!s_j7_provider_result) return false;
    *out = s_j7;
    return true;
}

static void j7_good(void)
{
    s_j7.link_up = true;
    s_j7.peer_known = true;
    s_j7.peer_protocol = 19u;
    s_j7.peer_version_compatible = true;
    s_j7.flags = SAFETY_FLAG_TEMP_VALID;
    s_j7.tc_temp_c = 812.5f;
    s_j7.age_ms = 100u;
}

static void test_j7_virtual_channel(void)
{
    TEST_CHECK(THERMO_SNAPSHOT_CHANNELS == MAX31856_CHANNEL_COUNT + 1 && THERMO_J7_CHANNEL == 3,
               "snapshot has one virtual channel at index 3");
    j7_good();
    TEST_CHECK(thermo_j7_sample_ok(&s_j7), "J7: good sample is ok");
    thermo_j7_sample_t b;
    b = s_j7; b.link_up = false;
    TEST_CHECK(!thermo_j7_sample_ok(&b), "J7: link down is not ok");
    b = s_j7; b.peer_known = false;
    TEST_CHECK(!thermo_j7_sample_ok(&b), "J7: unknown peer is not ok");
    b = s_j7; b.peer_version_compatible = false;
    TEST_CHECK(!thermo_j7_sample_ok(&b), "J7: a version-incompatible peer is not ok");
    b = s_j7; b.peer_protocol = 18u;
    TEST_CHECK(!thermo_j7_sample_ok(&b), "J7: peer protocol 18 is not ok");
    b = s_j7; b.peer_protocol = 20u;
    TEST_CHECK(thermo_j7_sample_ok(&b), "J7: peer protocol 20 is ok");
    b = s_j7; b.flags = 0;
    TEST_CHECK(!thermo_j7_sample_ok(&b), "J7: TEMP_VALID clear is not ok");
    b = s_j7; b.flags |= SAFETY_FLAG_TC_NOT_INSTALLED;
    TEST_CHECK(!thermo_j7_sample_ok(&b), "J7: NOT_INSTALLED is not ok");
    b = s_j7; b.flags |= SAFETY_FLAG_TC_INJECTED;
    TEST_CHECK(!thermo_j7_sample_ok(&b), "J7: INJECTED is not ok");
    b = s_j7; b.tc_temp_c = NAN;
    TEST_CHECK(!thermo_j7_sample_ok(&b), "J7: NaN is not ok");
    b = s_j7; b.tc_temp_c = INFINITY;
    TEST_CHECK(!thermo_j7_sample_ok(&b), "J7: inf is not ok");
    b = s_j7; b.age_ms = MAX31856_CONTROL_MAX_AGE_MS;
    TEST_CHECK(thermo_j7_sample_ok(&b), "J7: age exactly at the bound is ok");
    b = s_j7; b.age_ms = MAX31856_CONTROL_MAX_AGE_MS + 1;
    TEST_CHECK(!thermo_j7_sample_ok(&b), "J7: age past the bound is not ok");
    b = s_j7; b.age_ms = 0xFFFFu;
    TEST_CHECK(!thermo_j7_sample_ok(&b), "J7: never-received age is not ok");
    TEST_CHECK(!thermo_j7_sample_ok(NULL), "J7: NULL is not ok");

    ThermoChannelSnapshot snap;
    thermo_channels_set_j7_provider(NULL);
    thermo_channels_read(NULL, &snap);
    TEST_CHECK(!snap.ok[THERMO_J7_CHANNEL] && isnan(snap.raw_c[THERMO_J7_CHANNEL]),
               "no provider: J7 channel is invalid (and bus-less read does not touch index 3)");
    thermo_channels_set_j7_provider(j7_test_provider);
    thermo_channels_read(NULL, &snap);
    TEST_CHECK(snap.ok[THERMO_J7_CHANNEL] && snap.raw_c[THERMO_J7_CHANNEL] == 812.5f,
               "provider: J7 channel carries the Pico sample even with no bus");
    TEST_CHECK(isnan(snap.cj_c[THERMO_J7_CHANNEL]), "J7 channel has no cold junction");
    tc_hold_bank_reset(); s_j7.flags |= SAFETY_FLAG_TC_INJECTED;
    thermo_channels_read(NULL, &snap);
    TEST_CHECK(!snap.ok[THERMO_J7_CHANNEL], "injected sample marks the channel not ok");
    j7_good();
    tc_hold_bank_reset(); s_j7_provider_result = false;
    thermo_channels_read(NULL, &snap);
    TEST_CHECK(!snap.ok[THERMO_J7_CHANNEL] && isnan(snap.raw_c[THERMO_J7_CHANNEL]),
               "unreadable link: J7 channel invalid");
    s_j7_provider_result = true;

    /* A J7 zone combines through the same path with count 4; an ESP-channel zone never sees it. */
    j7_good();
    thermo_channels_read(NULL, &snap);
    bool valid = false;
    float v = thermo_combine(snap.raw_c, snap.ok, THERMO_SNAPSHOT_CHANNELS, THERMO_MASK_SAFETY_TC, &valid);
    TEST_CHECK(valid && v == 812.5f, "thermo_combine count 4 mask bit 3 returns the J7 temperature");
    v = thermo_combine(snap.raw_c, snap.ok, THERMO_SNAPSHOT_CHANNELS, 0x07u, &valid);
    TEST_CHECK(!valid, "ESP-channel mask ignores the J7 channel");
    thermo_channels_set_j7_provider(NULL);
}

static void script_temp_burst(MAX31856Class *ch);

/* The stub tick counter is host-controlled (default 0); jump past any discard
 * window, then (ZR-36) make the one stale read the driver demands at/after the
 * deadline, which closes the window. */
static void advance_past_discard(MAX31856Class *ch)
{
    g_test_stub_tick += 100000u;
    if (ch->discard_active) {
        MAX31856Reading flush;
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_read(ch, &flush) == ESP_OK && flush.stale, "ZR-36: first read at/after the deadline is stale");
        TEST_CHECK(!ch->discard_active, "ZR-36: that read closes the window");
        s_drdy_asserted = false;
    }
}

static void script_cfg_readback(MAX31856Class *ch, uint8_t cr0, uint8_t cr1, uint8_t mask)
{
    uint8_t rx[4] = { 0x00, cr0, cr1, mask };
    TEST_CHECK(fake_spi_script_rx(&ch->dev, rx, sizeof(rx)) == HAL_OK, "script CR0..MASK read-back");
}

static void script_temp_burst(MAX31856Class *ch)
{
    uint8_t rx[7] = { 0x00, 0x19, 0x00, 0x3E, 0x80, 0x00, 0x00 };
    TEST_CHECK(fake_spi_script_rx(&ch->dev, rx, sizeof(rx)) == HAL_OK, "script temperature burst");
}

static void test_live_check_reconfig(MAX31856BusClass *bus, MAX31856Class *ch)
{
    (void)bus;
    MAX31856Config cfg;
    MAX31856_config_default(&cfg);
    cfg.auto_convert = true;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "configure channel (auto convert)");
    TEST_CHECK(MAX31856_set_fault_mask(ch, MAX31856_DEFAULT_FAULT_MASK) == ESP_OK, "set fault mask");
    TEST_CHECK(MAX31856_set_drdy_provider(bus, test_drdy_provider, NULL) == ESP_OK, "install DRDY provider");
    const uint8_t c0 = ch->cr0_shadow, c1 = ch->cr1_shadow, m = ch->mask_shadow;
    TEST_CHECK((c0 & MAX31856_CR0_CMODE) != 0, "shadow is auto-convert");

    size_t n = fake_spi_transfer_count();
    TEST_CHECK(MAX31856_live_check(ch, 1000u) == MAX31856_LIVE_NOT_DUE, "first call only arms the cadence");
    TEST_CHECK(MAX31856_live_check(ch, 1000u + MAX31856_LIVE_CHECK_INTERVAL_MS - 1u) == MAX31856_LIVE_NOT_DUE,
               "not due before the interval");
    TEST_CHECK(fake_spi_transfer_count() == n, "no SPI traffic while not due");

    uint32_t t = 1000u + MAX31856_LIVE_CHECK_INTERVAL_MS;
    script_cfg_readback(ch, c0, c1, m);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_OK, "matching read-back -> OK");
    TEST_CHECK(fake_spi_transfer_count() == n + 1, "exactly one read-back burst");
    const fake_spi_transfer_record_t *rec = fake_spi_transfer(n);
    TEST_CHECK(rec && rec->tx[0] == MAX31856_REG_CR0 && rec->tx_len == 4, "read-back burst starts at CR0, 3 registers");

    t += MAX31856_LIVE_CHECK_INTERVAL_MS;
    script_cfg_readback(ch, (uint8_t)(c0 | MAX31856_CR0_ONESHOT | MAX31856_CR0_FAULTCLR), c1, (uint8_t)(m ^ 0xC0u));
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_OK,
               "self-clearing CR0 bits and reserved MASK bits are not a mismatch");

    /* A healthy channel with a fresh conversion on record before the reset. */
    {
        MAX31856Reading pre;
        advance_past_discard(ch); /* ZR-30: configure's stale window has passed */
        s_drdy_asserted = true;
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_read(ch, &pre) == ESP_OK && thermo_reading_ok(&pre) && ch->has_good_result,
                   "healthy channel reads ok with a good conversion on record");
        /* j7ride: a conversion seen with ~DRDY asserted advances the true conversion counter by one; a read with DRDY
         * not asserted does not. */
        uint8_t cc = ch->conv_count;
        MAX31856Reading rr;
        s_drdy_asserted = false;
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_read(ch, &rr) == ESP_OK && rr.conv_count == cc && ch->conv_count == cc,
                   "j7ride: no DRDY asserted: conversion counter holds");
        s_drdy_asserted = true;
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_read(ch, &rr) == ESP_OK && rr.conv_count == (uint8_t)(cc + 1u),
                   "j7ride: a conversion seen with DRDY asserted advances the counter by one");
        /* L1: a failed read (SPI timeout) still reports the true counter, never 0. */
        uint8_t cc2 = ch->conv_count;
        fake_spi_inject_enqueue_timeout(&bus->hal_bus, 1);
        TEST_CHECK(MAX31856_read(ch, &rr) != ESP_OK && rr.conv_count == cc2 && cc2 != 0u,
                   "j7ride L1: a failed read carries the true conversion counter, not 0");
    }

    /* Part power-on-reset: CR0 = 00h (normally off), CR1 = 03h, MASK = FFh. */
    t += MAX31856_LIVE_CHECK_INTERVAL_MS;
    n = fake_spi_transfer_count();
    /* LOW-5: the first mismatching read-back changes nothing (one corrupted SPI
     * read must not cost the invalid window); a second one confirms. */
    script_cfg_readback(ch, 0x00u, 0x03u, 0xFFu);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_SUSPECT, "first CR0 mismatch -> SUSPECT only");
    TEST_CHECK(fake_spi_transfer_count() == n + 1, "suspect: just the read-back, no writes");
    TEST_CHECK(ch->has_good_result, "suspect: good-result history kept");
    TEST_CHECK(ch->live_mismatch_count == 0u, "suspect: not counted yet");
    TEST_CHECK(MAX31856_live_check(ch, t + MAX31856_LIVE_RECHECK_MS - 1u) == MAX31856_LIVE_NOT_DUE,
               "re-check not due before MAX31856_LIVE_RECHECK_MS");
    /* A matching re-check clears the suspicion: a later single mismatch is suspect again. */
    script_cfg_readback(ch, c0, c1, m);
    TEST_CHECK(MAX31856_live_check(ch, t + MAX31856_LIVE_RECHECK_MS) == MAX31856_LIVE_OK, "re-check matches -> OK");
    TEST_CHECK(ch->has_good_result && ch->live_mismatch_count == 0u, "transient glitch changed nothing");
    t += MAX31856_LIVE_CHECK_INTERVAL_MS + MAX31856_LIVE_RECHECK_MS;
    script_cfg_readback(ch, 0x00u, 0x03u, 0xFFu);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_SUSPECT, "mismatch again -> SUSPECT (not stale-confirmed)");
    /* REVIEW_ALL_FIXES L4: an unreadable re-check keeps the suspect stage (as the
     * lock-failure path does), so the next mismatch confirms instead of restarting. */
    t += MAX31856_LIVE_RECHECK_MS;
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 1);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_SPI_ERROR, "re-check with a failed SPI read -> SPI_ERROR");
    TEST_CHECK(ch->live_suspect, "an SPI error keeps the suspect stage");
    t += MAX31856_LIVE_CHECK_INTERVAL_MS; /* the error rescheduled the next check a full interval out */
    n = fake_spi_transfer_count();
    script_cfg_readback(ch, 0x00u, 0x03u, 0xFFu);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_RECONFIGURED, "mismatch after an SPI error still confirms (suspect survived the error) -> reconfigured");
    TEST_CHECK(ch->live_mismatch_count == 1u, "mismatch counted");
    TEST_CHECK(fake_spi_transfer_count() == n + 1 + 4 + 1, "one read-back plus stop/CR1/MASK/CR0 writes plus the ZR-23 DRDY release read");
    const fake_spi_transfer_record_t *last = fake_spi_transfer(n + 4);
    TEST_CHECK(last && last->tx[0] == (0x80u | MAX31856_REG_CR0) && last->tx[1] == c0,
               "final write restores CR0 (CMODE back on) from the shadow");
    const fake_spi_transfer_record_t *w1 = fake_spi_transfer(n + 1);
    TEST_CHECK(w1 && w1->tx[0] == (0x80u | MAX31856_REG_CR0) && (w1->tx[1] & MAX31856_CR0_CMODE) == 0,
               "first write stops conversions");
    TEST_CHECK(ch->cr0_shadow == c0 && ch->cr1_shadow == c1 && ch->mask_shadow == m, "shadows unchanged");

    /* Invalid until a fresh post-reconfigure conversion. */
    MAX31856Reading r;
    s_drdy_asserted = false;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK, "read after reconfigure");
    TEST_CHECK(r.age_ms == MAX31856_READING_AGE_UNKNOWN, "age UNKNOWN until a fresh conversion");
    TEST_CHECK(!thermo_reading_ok(&r), "reading is NOT ok before a fresh post-reconfigure conversion");
    advance_past_discard(ch); /* ZR-30: the repair's stale window has passed */
    s_drdy_asserted = true;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK, "read with DRDY asserted");
    TEST_CHECK(thermo_reading_ok(&r), "reading is ok again after a fresh conversion");

    /* CR1 and MASK mismatches alone also trigger it. */
    t += MAX31856_LIVE_CHECK_INTERVAL_MS;
    script_cfg_readback(ch, c0, (uint8_t)(c1 ^ 0x10u), m);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_SUSPECT, "CR1 mismatch -> suspect");
    t += MAX31856_LIVE_RECHECK_MS;
    script_cfg_readback(ch, c0, (uint8_t)(c1 ^ 0x10u), m);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_RECONFIGURED, "CR1 mismatch confirmed -> reconfigured");
    t += MAX31856_LIVE_CHECK_INTERVAL_MS;
    script_cfg_readback(ch, c0, c1, (uint8_t)(m ^ 0x01u));
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_SUSPECT, "MASK mismatch -> suspect");
    t += MAX31856_LIVE_RECHECK_MS;
    script_cfg_readback(ch, c0, c1, (uint8_t)(m ^ 0x01u));
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_RECONFIGURED, "MASK mismatch confirmed -> reconfigured");
}

/* Hardware model for ~DRDY: reading the temperature registers (a CJTH burst
 * read) releases it, a CR0 write does not. Applies every CJTH read made since
 * transfer index `mark` to the provider's flag. */
static void drdy_hw_model(size_t mark)
{
    for (size_t i = mark; i < fake_spi_transfer_count(); ++i) {
        const fake_spi_transfer_record_t *rec = fake_spi_transfer(i);
        if (rec && rec->tx_len >= 1 && rec->tx[0] == MAX31856_REG_CJTH) {
            s_drdy_asserted = false;
        }
    }
}

/* Value of the last register WRITE (address bit 7 set) to `reg` since `mark`;
 * returns -1 if none. out_last_reg gets the register of the very last write. */
static int last_write_since(size_t mark, uint8_t reg, int *out_last_reg)
{
    int val = -1;
    if (out_last_reg) *out_last_reg = -1;
    for (size_t i = mark; i < fake_spi_transfer_count(); ++i) {
        const fake_spi_transfer_record_t *rec = fake_spi_transfer(i);
        if (rec && rec->tx_len >= 2 && (rec->tx[0] & 0x80u)) {
            if (out_last_reg) *out_last_reg = (int)(rec->tx[0] & 0x7Fu);
            if ((rec->tx[0] & 0x7Fu) == reg) val = rec->tx[1];
        }
    }
    return val;
}

static bool wrote_cmode_since(size_t mark)
{
    for (size_t i = mark; i < fake_spi_transfer_count(); ++i) {
        const fake_spi_transfer_record_t *rec = fake_spi_transfer(i);
        if (rec && rec->tx_len >= 2 && rec->tx[0] == (0x80u | MAX31856_REG_CR0) &&
            (rec->tx[1] & MAX31856_CR0_CMODE)) {
            return true;
        }
    }
    return false;
}

/* ZR-14b/17/19/23/24: a failed step-2 or step-3 write does not deinit; the
 * reading is not ok at once and live_check repairs the part. Transfer index of
 * the failing write: step 1 = 0, DRDY release read = 1, step 2 = 2, step 3 = 3.
 * `new_cr1` is the CR1 the failed configure intended. */
static void configure_failure_case(MAX31856BusClass *bus, MAX31856Class *ch, int skip, bool auto_convert,
                                   uint8_t live_cr0, uint8_t live_cr1, uint8_t new_cr1, const char *tag)
{
    char msg[96];
    MAX31856Config cfg;
    MAX31856_config_default(&cfg);
    cfg.auto_convert = auto_convert;
    cfg.tc_type = 1; /* differs from whatever was configured before */
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, skip, 10);
    snprintf(msg, sizeof(msg), "%s: write failure is reported", tag);
    TEST_CHECK(MAX31856_configure(ch, &cfg) != ESP_OK, msg);
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    snprintf(msg, sizeof(msg), "%s: channel not deinit'd", tag);
    TEST_CHECK(ch->lock != NULL && ch->dev_attached, msg);
    snprintf(msg, sizeof(msg), "%s: cr1 shadow is the intended CR1", tag);
    TEST_CHECK(ch->cr1_shadow == new_cr1, msg);
    snprintf(msg, sizeof(msg), "%s: cr0 shadow is the intended CR0", tag);
    TEST_CHECK(((ch->cr0_shadow & MAX31856_CR0_CMODE) != 0) == auto_convert, msg);
    TEST_CHECK(ch->cfg_unconfirmed, "ZR-24: configuration flagged unconfirmed");
    TEST_CHECK(MAX31856_trigger_one_shot(ch) != ESP_OK, "ZR-24: trigger_one_shot refused while unconfirmed");

    MAX31856Reading r;
    s_drdy_asserted = false; /* a stopped/unconfirmed part asserts no new data */
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK, "read after failed configure");
    snprintf(msg, sizeof(msg), "%s: reads not ok, age UNKNOWN, stale", tag);
    TEST_CHECK(!thermo_reading_ok(&r) && r.age_ms == MAX31856_READING_AGE_UNKNOWN && r.stale, msg);
    TEST_CHECK(ch->has_good_result == false, "no good result after failure");

    /* Even a fresh DRDY must not give a good result while unconfirmed. */
    s_drdy_asserted = true;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && !thermo_reading_ok(&r) && !ch->has_good_result,
               "ZR-24: fresh DRDY while unconfirmed gives no good result");
    s_drdy_asserted = false;

    /* live_check: forced on the next call (no 5 s slot), suspect -> confirmed
     * 100 ms later -> rewrite succeeds. */
    uint32_t t = 100000u + (uint32_t)skip * 100000u;
    script_cfg_readback(ch, live_cr0, live_cr1, ch->mask_shadow);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_SUSPECT,
               "ZR-24: mismatch -> suspect on the very next call (not the 5 s slot)");
    t += MAX31856_LIVE_RECHECK_MS;
    script_cfg_readback(ch, live_cr0, live_cr1, ch->mask_shadow);
    advance_past_discard(ch); /* the failed configure's own window is over: only the repair's remains */
    s_drdy_asserted = true; /* a conversion completed under the old config */
    size_t mark = fake_spi_transfer_count();
    snprintf(msg, sizeof(msg), "%s: live_check repairs the channel", tag);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_RECONFIGURED, msg);
    TEST_CHECK(!ch->cfg_unconfirmed, "ZR-24: repair clears the unconfirmed flag");
    TEST_CHECK(last_write_since(mark, MAX31856_REG_CR1, NULL) == (int)new_cr1, "repair writes the intended CR1");
    int last_reg = -1;
    int cr0_last = last_write_since(mark, MAX31856_REG_CR0, &last_reg);
    if (auto_convert) {
        snprintf(msg, sizeof(msg), "%s: repair's last write is CR0 with CMODE", tag);
        TEST_CHECK(last_reg == MAX31856_REG_CR0 && cr0_last >= 0 && (cr0_last & MAX31856_CR0_CMODE),
                   msg);
    } else {
        snprintf(msg, sizeof(msg), "%s: one-shot repair never turns CMODE on", tag);
        TEST_CHECK(!wrote_cmode_since(mark), msg);
    }
    /* ZR-23: the repair issued the dummy temperature read, which releases DRDY. */
    drdy_hw_model(mark);
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && r.stale && !thermo_reading_ok(&r),
               "ZR-23: stale pre-repair conversion discarded after a repair");
    /* ZR-30: a conversion of the OLD config that finishes after the dummy read
     * (inside the window) asserts DRDY but is stale. */
    s_drdy_asserted = true;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && r.stale && !ch->has_good_result,
               "ZR-30: DRDY inside the discard window after a repair is stale");
    advance_past_discard(ch);
    s_drdy_asserted = true;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && (!auto_convert || thermo_reading_ok(&r)),
               "reads ok again after the repair (continuous only)");
    /* one-shot parts are never `continuous`, so ok stays false by design */
}

/* ZR-23: DRDY pending from before a (successful) tc_type change must not make
 * the first reading afterwards fresh. */
static void test_configure_discards_pending_drdy(MAX31856BusClass *bus, MAX31856Class *ch)
{
    (void)bus;
    MAX31856Config cfg;
    MAX31856_config_default(&cfg);
    cfg.auto_convert = true;
    cfg.tc_type = 3;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-23 baseline configure");
    TEST_CHECK(!ch->cfg_unconfirmed, "successful configure leaves no unconfirmed flag");
    s_drdy_asserted = true; /* conversion under the old type, not yet read */
    size_t mark = fake_spi_transfer_count();
    cfg.tc_type = 1;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-23 tc_type change");
    bool burst = false;
    for (size_t i = mark; i < fake_spi_transfer_count(); ++i) {
        const fake_spi_transfer_record_t *rec = fake_spi_transfer(i);
        if (rec && rec->tx[0] == MAX31856_REG_CJTH) burst = true;
    }
    TEST_CHECK(burst, "ZR-23: configure issued the DRDY-releasing temperature burst");
    drdy_hw_model(mark);
    MAX31856Reading r;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && r.stale && !thermo_reading_ok(&r),
               "ZR-23: first reading after a tc_type change is not ok");
}

static void test_configure_step3_failure(MAX31856BusClass *bus, MAX31856Class *ch)
{
    /* step 2 fails: part holds stopped CR0 (oc_detect MODE1 = 0x10) and the old CR1. */
    configure_failure_case(bus, ch, 2, true, 0x10u, 0x03u, 0x01u, "ZR-17 step-2");
    /* one-shot variant of the same failure. */
    configure_failure_case(bus, ch, 2, false, 0x10u, 0x03u, 0x01u, "ZR-22 step-2 one-shot");
    /* step 3 fails: part holds stopped CR0 and the new CR1. */
    configure_failure_case(bus, ch, 3, true, 0x10u, 0x01u, 0x01u, "ZR-17 step-3");
}

static void test_configure_clears_good_result(MAX31856BusClass *bus, MAX31856Class *ch)
{
    (void)bus;
    MAX31856Config cfg;
    MAX31856_config_default(&cfg);
    cfg.auto_convert = true;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "configure");
    ch->has_good_result = true;
    ch->last_good_tick = xTaskGetTickCount();
    cfg.tc_type = 2;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "reconfigure with new tc_type");
    TEST_CHECK(ch->has_good_result == false, "ZR-20: configure drops the old good-result history");
}

/* Scripts a read-back that differs from the shadows (part reset / unrepaired). */
static void script_mismatch(MAX31856Class *ch)
{
    script_cfg_readback(ch, 0x00u, (uint8_t)(ch->cr1_shadow ^ 0x10u), ch->mask_shadow);
}

static void script_match(MAX31856Class *ch)
{
    script_cfg_readback(ch, (uint8_t)(ch->cr0_shadow), ch->cr1_shadow, ch->mask_shadow);
}

/* One forced repair attempt (SUSPECT then confirm) whose first write fails.
 * Returns the confirming call's result; `t` is advanced. */
static MAX31856LiveCheckResult failed_repair_cycle(MAX31856Class *ch, MAX31856BusClass *bus, uint32_t *t)
{
    script_mismatch(ch);
    MAX31856LiveCheckResult r1 = MAX31856_live_check(ch, *t);
    TEST_CHECK(r1 == MAX31856_LIVE_SUSPECT, "repair cycle: mismatch -> SUSPECT");
    *t += MAX31856_LIVE_RECHECK_MS;
    script_mismatch(ch);
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 1, 1); /* first repair write fails */
    MAX31856LiveCheckResult r2 = MAX31856_live_check(ch, *t);
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    return r2;
}

static void test_zr29_to_zr34(MAX31856BusClass *bus, MAX31856Class *ch)
{
    MAX31856Config cfg;
    MAX31856_config_default(&cfg);
    cfg.auto_convert = true;
    MAX31856Reading r;
    uint32_t t = 2000000u;
    const uint32_t base_mismatches = ch->live_mismatch_count;

    /* M2: a failed DRDY-release dummy read (transfer index 1, one timeout) fails closed. */
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-29 baseline configure");
    cfg.tc_type = 1;
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 1, 1);
    TEST_CHECK(MAX31856_configure(ch, &cfg) != ESP_OK, "ZR-29: failed dummy read fails configure");
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    TEST_CHECK(ch->cfg_unconfirmed, "ZR-29: failed dummy read leaves the config unconfirmed");

    /* M4: second check under 100 ms after SUSPECT is NOT_DUE (the flag forces only the first). */
    script_mismatch(ch);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_SUSPECT, "ZR-29: forced check -> SUSPECT");
    size_t n = fake_spi_transfer_count();
    TEST_CHECK(MAX31856_live_check(ch, t + MAX31856_LIVE_RECHECK_MS - 1u) == MAX31856_LIVE_NOT_DUE,
               "ZR-29: recheck under 100 ms is NOT_DUE while forced");
    TEST_CHECK(fake_spi_transfer_count() == n, "ZR-29: no SPI traffic before the recheck is due");
    t += MAX31856_LIVE_RECHECK_MS;

    /* M3 + ZR-32: failed repairs keep the flag; after 3, back off to the 5 s interval. */
    script_mismatch(ch);
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 1, 1);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_RECONFIG_FAILED, "ZR-29: failed repair write reported");
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    TEST_CHECK(ch->cfg_unconfirmed, "ZR-29: a failed repair keeps the flag set");
    t += MAX31856_LIVE_RECHECK_MS;
    TEST_CHECK(failed_repair_cycle(ch, bus, &t) == MAX31856_LIVE_RECONFIG_FAILED, "ZR-32: 2nd repair fails");
    t += MAX31856_LIVE_RECHECK_MS;
    TEST_CHECK(failed_repair_cycle(ch, bus, &t) == MAX31856_LIVE_RECONFIG_FAILED, "ZR-32: 3rd repair fails");
    TEST_CHECK(ch->cfg_unconfirmed && ch->repair_fail_count >= 3u, "ZR-32: 3 failures -> backoff, still fail-closed");
    TEST_CHECK(ch->live_mismatch_count == base_mismatches + 3u, "ZR-32: counter counts the 3 fast tries only");
    t += MAX31856_LIVE_RECHECK_MS;
    n = fake_spi_transfer_count();
    TEST_CHECK(MAX31856_live_check(ch, t + 1000u) == MAX31856_LIVE_NOT_DUE &&
               fake_spi_transfer_count() == n, "ZR-32: backed off: no check within the 5 s interval");
    t += MAX31856_LIVE_CHECK_INTERVAL_MS + 1000u;
    TEST_CHECK(failed_repair_cycle(ch, bus, &t) == MAX31856_LIVE_RECONFIG_FAILED, "ZR-32: 5 s retry still fails");
    TEST_CHECK(ch->live_mismatch_count == base_mismatches + 3u && ch->cfg_unconfirmed,
               "ZR-32: backed-off passes do not inflate the counter");

    /* ZR-33: refused while unconfirmed. */
    n = fake_spi_transfer_count();
    TEST_CHECK(MAX31856_clear_faults(ch) == ESP_ERR_INVALID_STATE, "ZR-33: clear_faults refused while unconfirmed");
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, MAX31856_CR0_CMODE) == ESP_ERR_INVALID_STATE,
               "ZR-33: write_reg CR0 with CMODE refused while unconfirmed");
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, MAX31856_CR0_ONESHOT) == ESP_ERR_INVALID_STATE,
               "ZR-33: write_reg CR0 with ONESHOT refused while unconfirmed");
    TEST_CHECK(fake_spi_transfer_count() == n, "ZR-33: refusals issue no SPI traffic");

    /* M1 + ZR-31 (no DRDY provider): a matching read-back clears the flag AND re-arms. */
    TEST_CHECK(MAX31856_set_drdy_provider(bus, NULL, NULL) == ESP_OK, "remove DRDY provider");
    t += MAX31856_LIVE_CHECK_INTERVAL_MS;
    script_match(ch);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_OK, "ZR-29: matching read-back -> OK");
    TEST_CHECK(!ch->cfg_unconfirmed, "ZR-29: matching read-back clears the flag");
    TEST_CHECK(ch->repair_fail_count == 0u, "ZR-32: match resets the repair backoff");
    TEST_CHECK(ch->result_pending, "ZR-31: matching read-back re-arms the result (CMODE)");
    TEST_CHECK(MAX31856_clear_faults(ch) == ESP_OK, "ZR-33: clear_faults allowed once confirmed");
    advance_past_discard(ch);
    script_temp_burst(ch);
    uint8_t cc_nodrdy = ch->conv_count;
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && !r.stale && ch->has_good_result,
               "ZR-31: without a DRDY provider the channel reads fresh again after the match");
    TEST_CHECK(r.conv_count == cc_nodrdy && ch->conv_count == cc_nodrdy,
               "j7ride: without a DRDY provider the conversion counter never advances on timing alone");
    TEST_CHECK(MAX31856_set_drdy_provider(bus, test_drdy_provider, NULL) == ESP_OK, "restore DRDY provider");

    /* M1 variant: step-3 write lands but reports a timeout, then a matching read-back. */
    cfg.tc_type = 3;
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 3, 1);
    TEST_CHECK(MAX31856_configure(ch, &cfg) != ESP_OK, "ZR-29: step-3 timeout reported");
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    TEST_CHECK(ch->cfg_unconfirmed, "ZR-29: step-3 timeout leaves the flag set");
    t += MAX31856_LIVE_CHECK_INTERVAL_MS;
    script_match(ch); /* the write actually landed */
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_OK && !ch->cfg_unconfirmed,
               "ZR-29: matching read-back after a landed-but-timed-out write clears the flag");

    /* M5: a successful configure after a failed one clears the flag. */
    cfg.tc_type = 1;
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 2, 1);
    TEST_CHECK(MAX31856_configure(ch, &cfg) != ESP_OK && ch->cfg_unconfirmed, "ZR-29: failed configure sets the flag");
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-29: later configure succeeds");
    TEST_CHECK(!ch->cfg_unconfirmed, "ZR-29: successful configure clears the flag");

    /* ZR-30: a DRDY inside the window after configure is stale; one-shot refused; after it, fresh. */
    g_test_stub_tick = 5000000u;
    cfg.tc_type = 2;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-30 configure");
    s_drdy_asserted = true; /* old-config conversion finishing after the dummy read */
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && r.stale && !ch->has_good_result,
               "ZR-30: DRDY inside the discard window is stale, no good result");
    TEST_CHECK(MAX31856_trigger_one_shot(ch) == ESP_ERR_NOT_FINISHED, "ZR-39: one-shot inside the window is NOT_FINISHED");
    g_test_stub_tick += 10u;
    s_drdy_asserted = true;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && r.stale, "ZR-30: still stale 10 ms later");
    advance_past_discard(ch);
    s_drdy_asserted = true;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && !r.stale && ch->has_good_result,
               "ZR-30: fresh once the window has passed");
}

/* Index of the first CJTH (dummy/temperature) read and of the first CR0 write
 * with ONESHOT set since `mark`; -1 when none. */
static void find_cjth_and_oneshot(size_t mark, int *cjth_idx, int *oneshot_idx)
{
    *cjth_idx = -1;
    *oneshot_idx = -1;
    for (size_t i = mark; i < fake_spi_transfer_count(); ++i) {
        const fake_spi_transfer_record_t *rec = fake_spi_transfer(i);
        if (!rec || rec->tx_len < 1) continue;
        if (rec->tx[0] == MAX31856_REG_CJTH && *cjth_idx < 0) *cjth_idx = (int)i;
        if (rec->tx[0] == (0x80u | MAX31856_REG_CR0) && rec->tx_len >= 2 &&
            (rec->tx[1] & MAX31856_CR0_ONESHOT) && *oneshot_idx < 0) *oneshot_idx = (int)i;
    }
}

/* A second read 10 ms after a first stale one: still stale only while the window is genuinely open. */
static void check_still_in_window(MAX31856Class *ch, const char *msg)
{
    MAX31856Reading r2;
    g_test_stub_tick += 10u;
    s_drdy_asserted = true;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r2) == ESP_OK && r2.stale && !ch->has_good_result, msg);
}

/* ZR-36 .. ZR-40 (REVIEW of the ZR-30 discard window). */
static void test_zr36_to_zr40(MAX31856BusClass *bus, MAX31856Class *ch)
{
    MAX31856Config cfg;
    MAX31856_config_default(&cfg);
    MAX31856Reading r;
    uint32_t t = 9000000u;
    size_t mark;

    /* --- ZR-36(b): one-shot, auto_convert=false, no read lands inside the window. --- */
    cfg.auto_convert = true;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-36 baseline configure");
    advance_past_discard(ch);
    cfg.auto_convert = false;
    cfg.tc_type = 1;
    g_test_stub_tick = 20000000u;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-36 one-shot configure");
    s_drdy_asserted = true; /* old conversion completes after the dummy read; nobody reads */
    g_test_stub_tick += 100000u; /* the whole window passes with no read */
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && r.stale && !ch->has_good_result,
               "ZR-36: first read after the deadline still reports the stale DRDY as stale");
    TEST_CHECK(!ch->discard_active, "ZR-36: that read closes the window");

    /* --- ZR-36(c): trigger_one_shot releases a pending ~DRDY before the ONESHOT write. --- */
    cfg.tc_type = 2;
    g_test_stub_tick += 100000u;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-36 one-shot configure 2");
    s_drdy_asserted = true;
    g_test_stub_tick += 100000u; /* window passed, window flag still set, no read */
    mark = fake_spi_transfer_count();
    TEST_CHECK(MAX31856_trigger_one_shot(ch) == ESP_OK, "ZR-36: one-shot allowed after the deadline");
    int cj = -1, os = -1;
    find_cjth_and_oneshot(mark, &cj, &os);
    TEST_CHECK(cj >= 0 && os >= 0 && cj < os, "ZR-36: trigger issues the DRDY-releasing read BEFORE the ONESHOT write");
    TEST_CHECK(!ch->discard_active, "ZR-36: trigger closes an expired window");
    drdy_hw_model(mark);
    s_drdy_asserted = true; /* the new conversion completes */
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && !r.stale && ch->has_good_result,
               "ZR-36: the triggered conversion reads fresh and good");

    /* --- ZR-36(a): continuous, avg 1 -> 16: the window covers the NEW conversion time. --- */
    cfg.auto_convert = true;
    cfg.avg_mode = 0;
    g_test_stub_tick += 100000u;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-36 avg 1 configure");
    advance_past_discard(ch);
    cfg.avg_mode = 4; /* 16 samples */
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-36 avg 16 configure");
    g_test_stub_tick += 300u; /* past the old (avg 1) one-shot time, far inside the new one */
    s_drdy_asserted = true;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && r.stale && !ch->has_good_result,
               "ZR-36: avg 1 -> 16 window outlasts the old config conversion time");
    check_still_in_window(ch, "ZR-36: avg 1 -> 16 window still open after the old config time");
    /* and the reverse: 16 -> 1 keeps the OLD (longer) conversion time. */
    advance_past_discard(ch);
    cfg.avg_mode = 0;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-36 avg 16 -> 1 configure");
    g_test_stub_tick += 300u;
    s_drdy_asserted = true;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && r.stale && !ch->has_good_result,
               "ZR-36: avg 16 -> 1 window covers the old config conversion time");
    check_still_in_window(ch, "ZR-36: avg 16 -> 1 window still open for the old config time");
    advance_past_discard(ch);

    /* --- ZR-37: matching read-back with the flag set releases ~DRDY and opens the window. --- */
    cfg.auto_convert = true;
    cfg.tc_type = 3;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-37 baseline configure");
    advance_past_discard(ch);
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 3, 1); /* step-3 write lands but times out */
    cfg.tc_type = 1;
    TEST_CHECK(MAX31856_configure(ch, &cfg) != ESP_OK && ch->cfg_unconfirmed, "ZR-37: step-3 timeout sets the flag");
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    g_test_stub_tick += 100000u;
    ch->discard_active = false; /* the configure window is irrelevant here */
    s_drdy_asserted = true;     /* stale DRDY still asserted */
    t += MAX31856_LIVE_CHECK_INTERVAL_MS;
    script_match(ch);
    mark = fake_spi_transfer_count();
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_OK && !ch->cfg_unconfirmed, "ZR-37: match clears the flag");
    find_cjth_and_oneshot(mark, &cj, &os);
    TEST_CHECK(cj >= 0, "ZR-37: the match path issues the DRDY-releasing read");
    TEST_CHECK(ch->discard_active, "ZR-37: the match path starts the discard window");
    drdy_hw_model(mark);
    s_drdy_asserted = true;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && r.stale && !ch->has_good_result,
               "ZR-37: DRDY inside the match path window is stale");
    advance_past_discard(ch);
    /* the dummy read fails: the flag must stay set. */
    cfg.tc_type = 3;
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 3, 1);
    TEST_CHECK(MAX31856_configure(ch, &cfg) != ESP_OK && ch->cfg_unconfirmed, "ZR-37: flag set again");
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    t += MAX31856_LIVE_CHECK_INTERVAL_MS;
    script_match(ch);
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 1, 1); /* read-back ok, dummy read times out */
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_SPI_ERROR && ch->cfg_unconfirmed,
               "ZR-37: a failed dummy read keeps the flag set");
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    t += MAX31856_LIVE_CHECK_INTERVAL_MS;
    script_match(ch);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_OK && !ch->cfg_unconfirmed, "ZR-37: next match clears it");
    advance_past_discard(ch);

    /* --- ZR-31 disarm branch: one-shot shadow, match clears the flag and disarms. --- */
    cfg.auto_convert = false;
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 2, 1); /* CR1 write fails */
    TEST_CHECK(MAX31856_configure(ch, &cfg) != ESP_OK && ch->cfg_unconfirmed, "ZR-31: one-shot configure failure");
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    TEST_CHECK(!(ch->cr0_shadow & MAX31856_CR0_CMODE), "ZR-31: one-shot shadow has CMODE off");
    ch->result_pending = true;
    t += MAX31856_LIVE_CHECK_INTERVAL_MS;
    script_match(ch);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_OK && !ch->cfg_unconfirmed, "ZR-31: one-shot match clears the flag");
    TEST_CHECK(!ch->result_pending, "ZR-31: one-shot match disarms the result");
    advance_past_discard(ch);

    /* --- ZR-38: the repair window covers the live config of the part, not just the shadows. --- */
    cfg.auto_convert = true;
    cfg.avg_mode = 0;
    cfg.tc_type = 3;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-38 configure avg 1");
    advance_past_discard(ch);
    t += MAX31856_LIVE_CHECK_INTERVAL_MS;
    script_cfg_readback(ch, 0x00u, 0x43u, ch->mask_shadow); /* part reset to avg 16 / type 3 */
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_SUSPECT, "ZR-38: suspect");
    t += MAX31856_LIVE_RECHECK_MS;
    script_cfg_readback(ch, 0x00u, 0x43u, ch->mask_shadow);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_RECONFIGURED, "ZR-38: repaired");
    g_test_stub_tick += 300u;
    s_drdy_asserted = true;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_read(ch, &r) == ESP_OK && r.stale && !ch->has_good_result,
               "ZR-38: repair window is sized from the live (avg 16) config");
    check_still_in_window(ch, "ZR-38: repair window still open for the live (avg 16) config time");
    advance_past_discard(ch);

    /* --- ZR-39: error code split. --- */
    cfg.auto_convert = false;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-39 one-shot configure");
    TEST_CHECK(MAX31856_trigger_one_shot(ch) == ESP_ERR_NOT_FINISHED, "ZR-39: in-window trigger is NOT_FINISHED");
    advance_past_discard(ch);
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 2, 1);
    TEST_CHECK(MAX31856_configure(ch, &cfg) != ESP_OK && ch->cfg_unconfirmed, "ZR-39: unconfirmed again");
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    TEST_CHECK(MAX31856_trigger_one_shot(ch) == ESP_ERR_INVALID_STATE, "ZR-39: unconfirmed stays INVALID_STATE");
    ch->cfg_unconfirmed = false;
    advance_past_discard(ch);

    /* --- ZR-40: repair_fail_count is a bounded cycle (backoff = count >= 3, log rate stays 1/12). --- */
    cfg.auto_convert = true;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-40 configure");
    advance_past_discard(ch);
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 2, 1);
    TEST_CHECK(MAX31856_configure(ch, &cfg) != ESP_OK && ch->cfg_unconfirmed, "ZR-40: unconfirmed");
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    bool in_range = true, saw_12 = false, saw_14 = false, back_to_3 = false;
    for (int i = 0; i < 40; ++i) {
        t += MAX31856_LIVE_CHECK_INTERVAL_MS + 1000u;
        (void)failed_repair_cycle(ch, bus, &t);
        if (ch->repair_fail_count > 14u || (i >= 2 && ch->repair_fail_count < 3u)) in_range = false;
        if (ch->repair_fail_count == 12u) saw_12 = true;
        if (ch->repair_fail_count == 14u) saw_14 = true;
        if (saw_14 && ch->repair_fail_count == 3u) back_to_3 = true; /* ZR-44: saturation wraps to 3, not stuck at 14 */
        t += MAX31856_LIVE_RECHECK_MS;
    }
    TEST_CHECK(in_range && saw_12, "ZR-40: repair_fail_count cycles within 3..14, never wraps to 0");
    TEST_CHECK(saw_14 && back_to_3, "ZR-44: count reaches 14 and returns to 3 (log rate keeps cycling)");
    t += MAX31856_LIVE_CHECK_INTERVAL_MS + 1000u;
    script_match(ch);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_OK && ch->repair_fail_count == 0u, "ZR-40: match resets the count");
    advance_past_discard(ch);
}

/* ZR-42 .. ZR-46 (REVIEW of the MAX31856 discard window). */
static void test_zr42_to_zr46(MAX31856BusClass *bus, MAX31856Class *ch)
{
    MAX31856Config cfg;
    MAX31856_config_default(&cfg);
    cfg.auto_convert = true;
    cfg.avg_mode = 4; /* 16 samples */
    cfg.tc_type = 3;
    g_test_stub_tick += 100000u;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK, "ZR-42 avg16 baseline configure");
    advance_past_discard(ch);
    cfg.avg_mode = 0;
    const uint32_t old_conv_ms = MAX31856_conversion_time_ms(ch, true); /* avg 16: the longer side */
    const uint32_t t0 = g_test_stub_tick;
    TEST_CHECK(MAX31856_configure(ch, &cfg) == ESP_OK && ch->discard_active, "ZR-42 avg16 -> 1 configure");
    const uint32_t long_deadline = ch->discard_until_tick;
    /* ZR-43/48: the window is the helper's ticks for the longer side (stub period 1 ms). */
    TEST_CHECK(long_deadline - t0 == max31856_discard_ticks(old_conv_ms, (uint32_t)portTICK_PERIOD_MS),
               "ZR-43: the window length is max31856_discard_ticks of the longer conversion time");
    /* ZR-48: rounding with literal values (the stub period is 1 ms, so pass others). */
    TEST_CHECK(max31856_discard_ticks(1u, 10u) == 2u && max31856_discard_ticks(10u, 10u) == 2u &&
                   max31856_discard_ticks(11u, 10u) == 3u && max31856_discard_ticks(0u, 10u) == 1u &&
                   max31856_discard_ticks(5u, 1u) == 6u,
               "ZR-48: ms rounds up to whole ticks plus one (period 10 and 1)");
    /* ZR-42: a later, shorter window (match path sized from the new avg 1 shadows) keeps the open deadline. */
    ch->cfg_unconfirmed = true;
    g_test_stub_tick += 5u;
    uint32_t t = 3000000u;
    t += MAX31856_LIVE_CHECK_INTERVAL_MS;
    script_match(ch);
    TEST_CHECK(MAX31856_live_check(ch, t) == MAX31856_LIVE_OK && !ch->cfg_unconfirmed, "ZR-42: match path ran");
    TEST_CHECK(ch->discard_active && ch->discard_until_tick == long_deadline,
               "ZR-42: a shorter later window does not shorten the open one");
    advance_past_discard(ch);

    /* ZR-46: CR1 write while converting opens the window. */
    TEST_CHECK(!ch->discard_active, "ZR-46 precondition: window closed");
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, (uint8_t)(ch->cr1_shadow ^ 0x01u)) == ESP_OK &&
                   ch->discard_active,
               "ZR-46: a CR1 write while converting opens the discard window");
    /* ZR-46: ONESHOT through write_reg is refused inside the window, like trigger_one_shot. */
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow | MAX31856_CR0_ONESHOT)) ==
                   ESP_ERR_NOT_FINISHED,
               "ZR-46: write_reg ONESHOT inside the window is NOT_FINISHED");
    advance_past_discard(ch);

    /* ZR-49(a): a CR0 config change (not CMODE) while converting opens the window. */
    TEST_CHECK(!ch->discard_active && (ch->cr0_shadow & MAX31856_CR0_CMODE), "ZR-49 precondition: converting, closed");
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow ^ 0x01u)) == ESP_OK &&
                   ch->discard_active,
               "ZR-49(a): a CR0 config change while converting opens the window");
    advance_past_discard(ch);
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow ^ 0x01u)) == ESP_OK,
               "ZR-49 restore CR0 bit");
    advance_past_discard(ch);

    /* ZR-54 (supersedes ZR-50): a CMODE-only toggle opens the window, either way. */
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow & ~MAX31856_CR0_CMODE)) == ESP_OK &&
                   ch->discard_active,
               "ZR-54: CMODE off alone opens the window");
    advance_past_discard(ch);
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow | MAX31856_CR0_CMODE)) == ESP_OK &&
                   ch->discard_active,
               "ZR-54: CMODE on alone opens the window");
    advance_past_discard(ch);

    /* ZR-54: identical writes do nothing extra. */
    ch->has_good_result = true;
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, ch->cr1_shadow) == ESP_OK && !ch->discard_active &&
                   ch->has_good_result,
               "ZR-54: an identical CR1 write opens no window and keeps has_good_result");
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, ch->cr0_shadow) == ESP_OK && !ch->discard_active &&
                   ch->has_good_result,
               "ZR-54: an identical CR0 write opens no window and keeps has_good_result");

    /* ZR-51/53/54: a CR1 or CR0 config change clears has_good_result and opens the window. */
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, (uint8_t)(ch->cr1_shadow ^ 0x01u)) == ESP_OK &&
                   ch->discard_active && !ch->has_good_result,
               "ZR-51/54: a CR1 change clears has_good_result and opens the window");
    advance_past_discard(ch);
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, (uint8_t)(ch->cr1_shadow ^ 0x01u)) == ESP_OK,
               "ZR-51 restore CR1 bit");
    advance_past_discard(ch);
    ch->has_good_result = true;
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow ^ 0x01u)) == ESP_OK &&
                   !ch->has_good_result,
               "ZR-53: a CR0 config change clears has_good_result");
    advance_past_discard(ch);
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow ^ 0x01u)) == ESP_OK,
               "ZR-53 restore CR0 bit");
    advance_past_discard(ch);

    /* ZR-52/54: CMODE on -> off, THEN a conversion finishes (DRDY after the write),
     * CR1 type change, read inside the window: stale, no good result. */
    {
        MAX31856Reading rs;
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow & ~MAX31856_CR0_CMODE)) == ESP_OK,
                   "ZR-54: CMODE off");
        advance_past_discard(ch);
        s_drdy_asserted = true; /* old-type conversion finishing after the drain */
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, (uint8_t)(ch->cr1_shadow ^ 0x01u)) == ESP_OK &&
                       ch->discard_active,
                   "ZR-54: CR1 type change after the late conversion opens a window");
        s_drdy_asserted = true;
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_read(ch, &rs) == ESP_OK && rs.stale && !ch->has_good_result,
                   "ZR-54: the late old-type conversion inside the window is stale, no good result");
        s_drdy_asserted = true; /* DRDY again, read at/after the deadline */
        advance_past_discard(ch); /* first read at the deadline is stale and closes the window */
        TEST_CHECK(!ch->has_good_result, "ZR-54: first read after the deadline is stale, no good result");
        s_drdy_asserted = false;
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, (uint8_t)(ch->cr1_shadow ^ 0x01u)) == ESP_OK,
                   "ZR-54 restore CR1 bit");
        advance_past_discard(ch);
    }

    /* ZR-54: a drain failure leaves the window open, sets cfg_unconfirmed, returns the error. */
    fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 1, 1); /* write ok, drain read fails */
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, (uint8_t)(ch->cr1_shadow ^ 0x01u)) != ESP_OK,
               "ZR-54: drain failure is reported");
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    TEST_CHECK(ch->discard_active && ch->cfg_unconfirmed && !ch->has_good_result,
               "ZR-54: drain failure leaves the window open and sets cfg_unconfirmed");
    ch->cfg_unconfirmed = false;
    advance_past_discard(ch);
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, (uint8_t)(ch->cr1_shadow ^ 0x01u)) == ESP_OK,
               "ZR-54 restore CR1 bit after drain failure");
    advance_past_discard(ch);

    /* ZR-55: a failed CR1 write protects like a change. */
    ch->has_good_result = true;
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 1);
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, (uint8_t)(ch->cr1_shadow ^ 0x01u)) != ESP_OK,
               "ZR-55: failed CR1 write is reported");
    fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
    TEST_CHECK(ch->cfg_unconfirmed && !ch->has_good_result && ch->discard_active,
               "ZR-55: failed CR1 write sets cfg_unconfirmed, drops good result, opens window");
    ch->cfg_unconfirmed = false;
    advance_past_discard(ch);

    /* ZR-57: failed CR1 write changing averaging 1 -> 16: the window is sized from the INTENDED value. */
    {
        const uint8_t shadow1 = (uint8_t)(ch->cr1_shadow & ~0x70u);
        const uint8_t intended = (uint8_t)(shadow1 | 0x40u); /* AVGSEL = 16 samples */
        ch->cr1_shadow = intended;
        const uint32_t ms16 = MAX31856_conversion_time_ms(ch, true);
        ch->cr1_shadow = shadow1;
        ch->cfg_unconfirmed = false;
        advance_past_discard(ch);
        ch->has_good_result = true;
        const uint32_t now = g_test_stub_tick;
        fake_spi_inject_enqueue_timeout(&bus->hal_bus, 1);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, intended) != ESP_OK, "ZR-57: failed avg CR1 write reported");
        fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
        TEST_CHECK(ch->discard_active &&
                       ch->discard_until_tick == now + max31856_discard_ticks(ms16, (uint32_t)portTICK_PERIOD_MS),
                   "ZR-57: window sized from the intended avg-16 value, not the old shadows");
        TEST_CHECK(ch->cr1_shadow == shadow1, "ZR-57: shadow keeps the old value");

        /* After the failed write, live_check: write did not land (chip == shadow). */
        uint32_t lt = 800000000u;
        TEST_CHECK(ch->cfg_unconfirmed && !ch->has_good_result, "ZR-57: unconfirmed before live_check");
        script_match(ch);
        TEST_CHECK(MAX31856_live_check(ch, lt) == MAX31856_LIVE_OK && !ch->cfg_unconfirmed,
                   "ZR-57: write did not land: match clears cfg_unconfirmed");
        advance_past_discard(ch);

        /* Write landed (chip differs from shadow): the mismatch path repairs to the shadow. */
        ch->has_good_result = true;
        fake_spi_inject_enqueue_timeout(&bus->hal_bus, 1);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, intended) != ESP_OK, "ZR-57: failed write again");
        fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
        advance_past_discard(ch);
        lt += MAX31856_LIVE_CHECK_INTERVAL_MS;
        script_cfg_readback(ch, ch->cr0_shadow, intended, ch->mask_shadow);
        TEST_CHECK(MAX31856_live_check(ch, lt) == MAX31856_LIVE_SUSPECT, "ZR-57: landed write -> SUSPECT");
        lt += MAX31856_LIVE_RECHECK_MS;
        script_cfg_readback(ch, ch->cr0_shadow, intended, ch->mask_shadow);
        size_t mark = fake_spi_transfer_count();
        TEST_CHECK(MAX31856_live_check(ch, lt) == MAX31856_LIVE_RECONFIGURED && !ch->cfg_unconfirmed,
                   "ZR-57: landed write is repaired to the shadow");
        TEST_CHECK(last_write_since(mark, MAX31856_REG_CR1, NULL) == (int)shadow1, "ZR-57: repair writes the shadow CR1");
        advance_past_discard(ch);
    }

    /* ZR-57: failed CR0 write (config change plus ONESHOT): protected. */
    {
        s_drdy_asserted = false;
        ch->result_pending = false; /* no dummy read before the ONESHOT write */
        ch->has_good_result = true;
        fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 1, 1);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0,
                                      (uint8_t)((ch->cr0_shadow ^ 0x01u) | MAX31856_CR0_ONESHOT)) != ESP_OK,
                   "ZR-57: failed CR0 write reported");
        fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
        TEST_CHECK(ch->discard_active && ch->cfg_unconfirmed && !ch->has_good_result,
                   "ZR-57: failed CR0 write opens the window, sets cfg_unconfirmed, drops good result");
        ch->cfg_unconfirmed = false;
        advance_past_discard(ch);
    }

    /* ZR-58: a failed write whose intended value equals the shadows needs no protection. */
    {
        s_drdy_asserted = false;
        ch->result_pending = false;
        ch->has_good_result = true;
        fake_spi_inject_enqueue_timeout(&bus->hal_bus, 1);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, ch->cr1_shadow) != ESP_OK,
                   "ZR-58: failed no-op CR1 write reported");
        fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
        TEST_CHECK(!ch->discard_active && !ch->cfg_unconfirmed && ch->has_good_result,
                   "ZR-58: no-op failed CR1 write: no window, no cfg_unconfirmed, good result kept");
        fake_spi_inject_enqueue_timeout_after(&bus->hal_bus, 1, 1);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow | MAX31856_CR0_ONESHOT)) != ESP_OK,
                   "ZR-58: failed ONESHOT-only CR0 write reported");
        fake_spi_inject_enqueue_timeout(&bus->hal_bus, 0);
        TEST_CHECK(!ch->discard_active && !ch->cfg_unconfirmed && ch->has_good_result,
                   "ZR-58: ONESHOT-only failed CR0 write: no window, no cfg_unconfirmed, good result kept");
    }

    /* ZR-56: ONESHOT plus a config change in one write: its result is stale inside the window. */
    {
        MAX31856Reading rs;
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0,
                                      (uint8_t)((ch->cr0_shadow ^ 0x01u) | MAX31856_CR0_ONESHOT)) == ESP_OK &&
                       ch->discard_active,
                   "ZR-56: ONESHOT plus config change opens the window");
        s_drdy_asserted = true; /* the one-shot latches inside the window */
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_read(ch, &rs) == ESP_OK && rs.stale && !ch->has_good_result,
                   "ZR-56: the combined write's one-shot result is not reported fresh");
        s_drdy_asserted = false;
        advance_past_discard(ch);
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow ^ 0x01u)) == ESP_OK,
                   "ZR-56 restore CR0 bit");
        advance_past_discard(ch);
    }

    /* ZR-54 INFO: late conversion latches INSIDE the CMODE-off window, CR1 write follows directly. */
    {
        MAX31856Reading rs;
        script_temp_burst(ch);
        MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow | MAX31856_CR0_CMODE)); /* known CMODE on */
        advance_past_discard(ch);
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow & ~MAX31856_CR0_CMODE)) == ESP_OK &&
                       ch->discard_active,
                   "ZR-54 info: CMODE off opens the window");
        s_drdy_asserted = true; /* latches inside the window */
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, (uint8_t)(ch->cr1_shadow ^ 0x01u)) == ESP_OK &&
                       ch->discard_active,
                   "ZR-54 info: CR1 write directly after the latch extends the window");
        s_drdy_asserted = true;
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_read(ch, &rs) == ESP_OK && rs.stale && !ch->has_good_result,
                   "ZR-54 info: read inside the extended window is stale, no good result");
        s_drdy_asserted = false;
        advance_past_discard(ch);
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, (uint8_t)(ch->cr1_shadow ^ 0x01u)) == ESP_OK,
                   "ZR-54 info restore CR1 bit");
        advance_past_discard(ch);
    }

    /* ZR-47: pending one-shot (CMODE off) + CR1 type change opens the window; the read in it is stale. */
    TEST_CHECK(MAX31856_trigger_one_shot(ch) == ESP_OK && ch->result_pending, "ZR-47: one-shot pending");
    script_temp_burst(ch);
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR1, (uint8_t)(ch->cr1_shadow ^ 0x02u)) == ESP_OK &&
                   ch->discard_active,
               "ZR-47: CR1 change with a pending one-shot opens the window");
    {
        MAX31856Reading rs;
        s_drdy_asserted = true;
        script_temp_burst(ch);
        TEST_CHECK(MAX31856_read(ch, &rs) == ESP_OK && rs.stale, "ZR-47: the old-type result inside the window is stale");
        s_drdy_asserted = false;
    }

    /* ZR-49(c): a ONESHOT write after the deadline issues the dummy read first and closes the window. */
    g_test_stub_tick += 100000u;
    TEST_CHECK(ch->discard_active, "ZR-49(c) precondition: window still flagged");
    size_t mark49 = fake_spi_transfer_count();
    TEST_CHECK(MAX31856_write_reg(ch, MAX31856_REG_CR0, (uint8_t)(ch->cr0_shadow | MAX31856_CR0_ONESHOT)) == ESP_OK,
               "ZR-49(c): ONESHOT write after the deadline succeeds");
    int cj49 = -1, os49 = -1;
    find_cjth_and_oneshot(mark49, &cj49, &os49);
    TEST_CHECK(cj49 >= 0 && os49 >= 0 && cj49 < os49 && !ch->discard_active,
               "ZR-49(c): dummy read BEFORE the ONESHOT write, window closed");
    advance_past_discard(ch);
}

static void test_zone_helpers(void)
{
    MAX31856Reading rd[3];
    memset(rd, 0, sizeof(rd));
    for (int i = 0; i < 3; i++) {
        rd[i].channel = (uint8_t)i;
        rd[i].tc_temperature_c = 100.0f * (float)(i + 1);
    }
    bool v = false;
    float c = thermo_zone_raw_from_readings(rd, 3, 0x01u, &v);
    TEST_CHECK(v && c == 100.0f, "identity mask 0 -> channel 0");
    c = thermo_zone_raw_from_readings(rd, 3, 0x06u, &v);
    TEST_CHECK(v && c == 250.0f, "mask 0b110 -> mean of channels 1,2 (LOW-1)");
    c = thermo_zone_raw_from_readings(rd, 3, 0x04u, &v);
    TEST_CHECK(v && c == 300.0f, "mask on channel 2 reads channel 2, not channel 0");
    rd[2].spi_failed = true;
    c = thermo_zone_raw_from_readings(rd, 3, 0x06u, &v);
    TEST_CHECK(v && c == 200.0f, "spi-failed masked channel dropped from the mean");
    c = thermo_zone_raw_from_readings(rd, 3, 0x04u, &v);
    TEST_CHECK(!v && isnan(c), "only masked channel failed -> invalid");
    rd[2].spi_failed = false;
    rd[2].stale = true; /* F1: stale = no new conversion for this reader, not an age: stays in the mean */
    c = thermo_zone_raw_from_readings(rd, 3, 0x06u, &v);
    TEST_CHECK(v && c == 250.0f, "F1: stale-flagged age-fresh channel stays in the mean");
    rd[2].stale = false;
    rd[2].continuous = true;
    rd[2].age_ms = MAX31856_CONTROL_MAX_AGE_MS + 1u;
    c = thermo_zone_raw_from_readings(rd, 3, 0x06u, &v);
    TEST_CHECK(v && c == 200.0f, "F1: age-expired channel is excluded from the mean");
    rd[2].continuous = false;
    rd[2].age_ms = 0u;
    rd[2].spi_failed = true;
    c = thermo_zone_raw_from_readings(rd, 3, 0x00u, &v);
    TEST_CHECK(!v && isnan(c), "empty mask -> invalid");
    c = thermo_zone_raw_from_readings(rd, 3, 0x08u, &v);
    TEST_CHECK(!v, "mask names an absent channel -> invalid");

    TEST_CHECK(thermo_channel_cal_applies(0, 0x01u), "identity mask: calibrate");
    TEST_CHECK(thermo_channel_cal_applies(2, 0x04u), "identity mask ch2: calibrate");
    TEST_CHECK(!thermo_channel_cal_applies(0, 0x03u), "combined mask: show raw (LOW-2)");
    TEST_CHECK(!thermo_channel_cal_applies(0, 0x02u), "remapped mask: show raw (LOW-2)");
    TEST_CHECK(!thermo_channel_cal_applies(0, 0x00u), "empty mask: show raw");
}

int main(void)
{
    printf("-- MAX31856 (hal_spi) --\n\n");

    /* MAX31856_read()/_configure()/etc take a real (non-NULL) FreeRTOS
     * mutex -- the semphr.h host stub defaults xSemaphoreTake() on a
     * non-NULL handle to pdFALSE (see that file's comment: test_esp_spi_owner.c
     * relies on that default to simulate a completion semaphore that never
     * gets given). This test needs the opposite -- an uncontended
     * single-threaded host test actually getting its own channel lock --
     * so it opts in here. */
    g_test_stub_semaphore_take_default = 1; /* pdTRUE */

    reset_all();

    MAX31856BusClass bus = {0};
    TEST_CHECK(MAX31856_bus_init(&bus, /*host=*/1, /*sclk=*/1, /*mosi=*/2, /*miso=*/3) == ESP_OK,
               "MAX31856_bus_init succeeds against fake_spi");
    TEST_CHECK(fake_spi_bus_is_live(&bus.hal_bus), "hal_spi_bus_init actually registered a live fake bus");

    // Every channel on the bus gets its own distinct cs_gpio and its own
    // check -- not just channel 0 -- so a bug that happens to work for one
    // channel (e.g. by coincidentally matching a HAL_CS_NONE default) cannot
    // hide behind the others. Storage lives here (not inside check_channel's
    // own frame) so bus->channels[i] never points at a dead stack frame.
    static MAX31856Class chs[MAX31856_CHANNEL_COUNT];
    for (uint8_t i = 0; i < MAX31856_CHANNEL_COUNT; ++i) {
        memset(&chs[i], 0, sizeof(chs[i]));
        check_channel(&bus, &chs[i], i);
    }

    // Fault-invalidates-temperature path, on the already-attached channel 0
    // (no re-init needed): proves that path still runs downstream of the new
    // hal_spi_transfer_polling() call, exactly as it did against the old
    // spi_owner_transfer_polling() call.
    uint8_t scripted_fault[7] = { 0x00, 0x19, 0x00, 0x3E, 0x80, 0x00, THERMO_FAULT_OPEN };
    TEST_CHECK(fake_spi_script_rx(&chs[0].dev, scripted_fault, sizeof(scripted_fault)) == HAL_OK,
               "script a burst response with OPEN faulted");
    MAX31856Reading reading;
    esp_err_t read_err2 = MAX31856_read(&chs[0], &reading);
    TEST_CHECK(read_err2 == ESP_OK, "MAX31856_read still succeeds (SPI transfer itself is fine)");
    TEST_CHECK(isnan(reading.tc_temperature_c), "OPEN fault NaNs tc_temperature_c even though the burst decoded fine");
    TEST_CHECK(reading.fault_status == THERMO_FAULT_OPEN, "fault_status reports OPEN");

    // 2026-09-06: MAX31856_bus_adopt() (the replacement for the
    // MAX31856_bus_init()->hal_spi_bus_init() path that used to hit the now-
    // removed ALREADY_INIT recovery on the KilnFW shared thermo/display bus
    // -- see MAX31856.h's doc comment) shares an already-live bus instead of
    // creating a new one. Verified here by adopting the same bus this test
    // already brought up above and confirming a channel attached through the
    // ADOPTED MAX31856BusClass reads back correctly and lands in the SAME
    // fake_spi transfer log as the channels attached above.
    MAX31856BusClass adopted_bus = {0};
    TEST_CHECK(MAX31856_bus_adopt(&adopted_bus, /*host=*/1, &bus.hal_bus) == ESP_OK,
               "MAX31856_bus_adopt succeeds against the already-live bus");
    TEST_CHECK(fake_spi_bus_is_live(&adopted_bus.hal_bus), "adopted MAX31856BusClass reads as live");

    static MAX31856Class adopted_ch;
    memset(&adopted_ch, 0, sizeof(adopted_ch));
    size_t before_adopt = fake_spi_transfer_count();
    check_channel(&adopted_bus, &adopted_ch, /*i=*/0);
    TEST_CHECK(fake_spi_transfer_count() == before_adopt + 1,
               "the adopted-bus channel's read landed in the SAME shared transfer log as the "
               "original bus's channels -- adopted and original share one underlying slot, not "
               "two independent SPI owners on one physical bus");

    test_reading_ok_staleness();
    test_j7_virtual_channel();
    test_live_check_reconfig(&bus, &chs[1]);
    test_zone_helpers();
    test_configure_step3_failure(&bus, &chs[2]);
    test_configure_clears_good_result(&bus, &chs[2]);
    test_configure_discards_pending_drdy(&bus, &chs[2]);
    test_zr29_to_zr34(&bus, &chs[2]);
    test_zr36_to_zr40(&bus, &chs[2]);
    test_zr42_to_zr46(&bus, &chs[2]);
    TEST_CHECK(!fake_spi_transfer_log_overflowed(),
               "ZR-34: transfer log never overflowed (log-scanning assertions are not vacuous)");

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
