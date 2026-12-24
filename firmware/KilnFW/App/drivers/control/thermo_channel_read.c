#include "thermo_channel_read.h"

#include <math.h>
#include "esp_attr.h"

#include "sim_backend.h"
#include "thermo_combine.h"
#include "tc_reading_hold.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "../common/uart_task_ids.h" /* SAFETY_FLAG_TEMP_VALID / _TC_NOT_INSTALLED / _TC_INJECTED */
#include "../persist/zones_thermo_mask.h" /* THERMO_MASK_SAFETY_TC */

static EXT_RAM_BSS_ATTR thermo_j7_provider_fn s_j7_provider;
/* One global written by every thermo_channels_read_live() caller; each read clears it first. Fail-safe: a concurrent reader can only reset it to false (the executor's j7w window then restarts), never leave a stale true. */
static EXT_RAM_BSS_ATTR bool s_j7_witness;

void thermo_channels_set_j7_provider(thermo_j7_provider_fn fn)
{
    s_j7_provider = fn;
}

bool thermo_j7_witness_ok(const thermo_j7_sample_t *s)
{
    return thermo_j7_sample_ok(s) && s->borrowed_known && !s->borrowed && s->placement_known && s->placement_chamber;
}

bool thermo_j7_witness_usable(void)
{
    return s_j7_witness;
}

bool thermo_j7_sample_ok(const thermo_j7_sample_t *s)
{
    if (!s || !s->link_up || !s->peer_known || !s->peer_version_compatible ||
        s->peer_protocol < THERMO_J7_MIN_PEER_PROTOCOL) {
        return false;
    }
    if ((s->flags & SAFETY_FLAG_TEMP_VALID) == 0u ||
        (s->flags & (SAFETY_FLAG_TC_NOT_INSTALLED | SAFETY_FLAG_TC_INJECTED)) != 0u) {
        return false;
    }
    /* Unsigned compare: SAFETY_LINK_AGE_NEVER (0xFFFF) is rejected too. */
    return isfinite(s->tc_temp_c) && s->age_ms <= MAX31856_CONTROL_MAX_AGE_MS;
}

bool thermo_reading_ok(const MAX31856Reading *r)
{
    if (!r) return false;
    bool fault_bits_bad = (r->fault_status & (0x01u | 0x02u | 0x40u | 0x80u)) != 0;
    /* AUDIT_THERMOCOUPLE MED-1: a continuously converting channel whose last
     * good conversion is older than MAX31856_CONTROL_MAX_AGE_MS (or has never
     * produced one: age_ms == AGE_UNKNOWN) is a frozen reading, not a
     * temperature -- e.g. a part that power-on-reset into normally-off mode.
     * Unsigned compare: UNKNOWN (UINT32_MAX) is rejected too. */
    bool too_old = r->continuous && (r->age_ms > MAX31856_CONTROL_MAX_AGE_MS);
    /* ZR-14: age UNKNOWN (no good conversion since init/reconfigure) is never ok,
     * continuous or not. One-shot channels get a real age after their first
     * triggered conversion, so they are not broken by this; they are still not
     * judged by how old it is. */
    if (r->age_ms == MAX31856_READING_AGE_UNKNOWN) too_old = true;
    return !r->spi_failed && !isnan(r->tc_temperature_c) && !fault_bits_bad && !too_old;
}

float thermo_zone_raw_from_readings(const MAX31856Reading *readings, size_t count,
                                    uint8_t thermo_mask, bool *out_valid)
{
    float ch_c[MAX31856_CHANNEL_COUNT];
    bool ch_ok[MAX31856_CHANNEL_COUNT];
    for (uint8_t i = 0; i < MAX31856_CHANNEL_COUNT; i++) {
        ch_c[i] = NAN;
        ch_ok[i] = false;
    }
    if (readings) {
        for (size_t r = 0; r < count; r++) {
            uint8_t ci = readings[r].channel;
            if (ci >= MAX31856_CHANNEL_COUNT) continue;
            ch_c[ci] = readings[r].tc_temperature_c;
            /* LOW-3: an age-expired or faulted channel of a multi-channel mask is left out of the mean (the combine
             * policy is "mean of the OK channels"), exactly as thermo_channels_read() judges it. */
            ch_ok[ci] = thermo_reading_ok(&readings[r]); /* F1: never .stale (shared DRDY, not an age) */
        }
    }
    return thermo_combine(ch_c, ch_ok, MAX31856_CHANNEL_COUNT, thermo_mask, out_valid);
}

float thermo_zone_raw_with_j7(const MAX31856Reading *readings, size_t count, uint8_t thermo_mask, bool *out_valid)
{
    if (thermo_mask != THERMO_MASK_SAFETY_TC) {
        return thermo_zone_raw_from_readings(readings, count, thermo_mask, out_valid);
    }
    /* A J7 zone has no ESP channel: read the safety link's sample under the same validity rule the control
     * snapshot uses (thermo_j7_sample_ok), so a bad sample still fails closed. */
    thermo_j7_sample_t j7 = { 0 };
    bool ok = s_j7_provider != NULL && s_j7_provider(&j7) && thermo_j7_sample_ok(&j7);
    if (out_valid) {
        *out_valid = ok;
    }
    return ok ? j7.tc_temp_c : NAN;
}

bool thermo_channel_cal_applies(uint8_t channel, uint8_t zone_thermo_mask)
{
    return channel < 8u && zone_thermo_mask == (uint8_t)(1u << channel);
}

void thermo_channels_read_live(MAX31856BusClass *bus, ThermoChannelSnapshot *out)
{
    for (uint8_t ci = 0; ci < THERMO_SNAPSHOT_CHANNELS; ci++) {
        out->raw_c[ci] = NAN;
        out->ok[ci] = false;
        out->cj_c[ci] = NAN;
        out->held[ci] = false;
    }
    /* Virtual channel 3 (J7): a lock-brief copy from the safety link, taken here -- before any
     * caller module lock -- and independent of the MAX31856 bus being usable. */
    s_j7_witness = false;
    if (s_j7_provider) {
        thermo_j7_sample_t j7 = { 0 };
        if (s_j7_provider(&j7)) {
            out->raw_c[THERMO_J7_CHANNEL] = j7.tc_temp_c;
            out->ok[THERMO_J7_CHANNEL] = thermo_j7_sample_ok(&j7);
            s_j7_witness = thermo_j7_witness_ok(&j7);
        }
    }
    if (!(sim_backend_enabled() || (bus && bus->initialized))) {
        return;
    }
    MAX31856Reading readings[MAX31856_CHANNEL_COUNT];
    size_t count = 0;
    if (sim_backend_enabled()) {
        sim_backend_read_all(readings, MAX31856_CHANNEL_COUNT, &count);
    } else {
        MAX31856_read_all(bus, readings, MAX31856_CHANNEL_COUNT, &count);
    }
    for (size_t i = 0; i < count; i++) {
        uint8_t ci = readings[i].channel;
        if (ci >= MAX31856_CHANNEL_COUNT) continue;
        out->raw_c[ci] = readings[i].tc_temperature_c;
        out->ok[ci] = thermo_reading_ok(&readings[i]);
        if (!readings[i].spi_failed) {
            out->cj_c[ci] = readings[i].cj_temperature_c;
        }
    }
}

/* tcdrop: every reading path takes its snapshot here, so the short last-trusted-value hold (tc_reading_hold.h) sits here once.
 * The Pico context frame reads its own raw readings (safety_link_frames.c) and is not affected. */
void thermo_channels_read(MAX31856BusClass *bus, ThermoChannelSnapshot *out)
{
    thermo_channels_read_live(bus, out);
    tc_hold_bank_apply(out->raw_c, out->ok, out->held, THERMO_SNAPSHOT_CHANNELS, (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS));
}

/* Run-start read: the hold is cleared (no trusted value yet, counters zero) and the start gate sees the LIVE readings, so a
 * thermocouple that has just dropped can never be masked into a start. */
void thermo_channels_read_start(MAX31856BusClass *bus, ThermoChannelSnapshot *out)
{
    tc_hold_bank_reset();
    thermo_channels_read_live(bus, out);
}
