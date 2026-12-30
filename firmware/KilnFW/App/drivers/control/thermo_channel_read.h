/* thermo_channel_read -- one shared "read every MAX31856 channel and apply
 * the sensor-validity filter" step, factored out 2026-09-24 so the filter
 * cannot drift between call sites again (it already had, silently: see
 * profile_executor_capture_baseline()'s missing fault_bits_bad check, fixed
 * in the same change that added this file).
 *
 * This step is also the SPI "producer call" CLAUDE.md's locking rule is
 * about -- MAX31856_read_all()/sim_backend_read_all() can block for up to
 * MAX31856_LOCK_TIMEOUT_MS per channel on a wedged bus. Every caller of
 * thermo_channels_read() must call it BEFORE taking its own module lock
 * (s_exec.lock / s_at.lock), never while holding one, and pass the
 * resulting snapshot into the locked section instead of reading through
 * the bus there. thermo_combine() (thermo_combine.h) remains the separate,
 * pure per-zone averaging step downstream of this one.
 *
 * Does not know about "zones" -- purely per physical channel, indexed the
 * same way MAX31856_read_all() indexes MAX31856Reading::channel. */
#ifndef THERMO_CHANNEL_READ_H
#define THERMO_CHANNEL_READ_H

#include <stdbool.h>
#include <stdint.h>

#include "hw/MAX31856.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ZONE_SENSOR_RELAY_FLEX_PLAN A2: the snapshot has one VIRTUAL channel past the MAX31856 bus,
 * index THERMO_J7_CHANNEL (3), carrying the RP2040's own J7 safety thermocouple, so a zone whose
 * thermo_mask is THERMO_MASK_SAFETY_TC (bit 3) combines through the same thermo_combine() path
 * (count THERMO_SNAPSHOT_CHANNELS = 4) as every ESP-channel zone. Its `ok` is the Pico-sample
 * validity rule below; cj_c[3] is always NAN (no cold-junction use for the virtual channel). */
#define THERMO_J7_CHANNEL        MAX31856_CHANNEL_COUNT
#define THERMO_SNAPSHOT_CHANNELS (MAX31856_CHANNEL_COUNT + 1)
/* The J7 zone entry exists only against a Pico that speaks protocol >= 19 (the context-push flag
 * and the S2 rule); an older peer would treat the zone as an ordinary unmeasured one. */
#define THERMO_J7_MIN_PEER_PROTOCOL 19u

typedef struct {
    float raw_c[THERMO_SNAPSHOT_CHANNELS];  /* the channel's reported temperature, or NAN if the
                                            * bus did not answer for it; NOT cleared when `ok`
                                            * is false (a faulted channel keeps its finite
                                            * value) -- always read it together with `ok`. */
    bool  ok[THERMO_SNAPSHOT_CHANNELS];     /* thermo_reading_ok(): !spi_failed && !isnan && !fault_bits_bad && !too_old */
    bool  held[THERMO_SNAPSHOT_CHANNELS];   /* tcdrop: raw_c/ok carry the last trusted value (a reading hold), not the live reading. Identification
                                            * (autotune fits, relay cycles, step windows) must not use a held sample. NOT set by the live read. */
    float cj_c[THERMO_SNAPSHOT_CHANNELS];   /* cold-junction reading, NAN where unavailable;
                                            * not gated by `ok` -- callers that use it
                                            * (autotune's SETTLING->STEPPING transition)
                                            * check isnan() themselves, same as before
                                            * this extraction. */
} ThermoChannelSnapshot;

/* One copy of the Pico J7 safety-thermocouple status fields (a narrow, lock-brief copy of
 * safety_link_status_t: safety_link_get_j7_sample()). `flags` carries SAFETY_FLAG_*. */
typedef struct {
    bool     link_up;
    bool     peer_known;
    uint16_t peer_protocol;
    bool     peer_version_compatible; /* INFO: the link accepted the peer's firmware version (not a mismatch) */
    uint8_t  flags;
    float    tc_temp_c;
    uint16_t age_ms;
    /* onezone1a: facts that decide whether J7 may serve as the second opinion of a one-zone kiln (never part of the A2 validity rule above).
     * Unknown means NOT usable: borrowed_known false (no V3 frame yet), placement_known false (Pico config not cached). */
    bool     borrowed_known;
    bool     borrowed;          /* the Pico reads a zone's forwarded reading instead of its own J7 */
    bool     placement_known;
    bool     placement_chamber; /* tc_placement_mode == CHAMBER_AGREED (J7 sits in the chamber), not EXTERNAL_OVERHEAT */
} thermo_j7_sample_t;

/* onezone1a: true when J7 may serve as a witness: the A2 sample rule (link up, protocol 19+, TEMP_VALID, not NOT_INSTALLED, not INJECTED, finite, at most 3 s old)
 * AND confirmed not borrowed AND placement CHAMBER_AGREED. Pure; exposed for host tests. */
bool thermo_j7_witness_ok(const thermo_j7_sample_t *s);
/* The result of thermo_j7_witness_ok() for the sample taken by the latest thermo_channels_read_live(); false before any read, with no provider, or when the provider fails. */
bool thermo_j7_witness_usable(void);

/* A2 validity rule for the virtual J7 channel: link up, peer protocol >= 19, TEMP_VALID set,
 * TC_NOT_INSTALLED and TC_INJECTED clear, finite value, and age_ms <= MAX31856_CONTROL_MAX_AGE_MS
 * (an unknown/never age is rejected). Anything else is a sensor fault for the zone, handled like a
 * faulted MAX31856 channel. Pure; exposed for host tests. */
bool thermo_j7_sample_ok(const thermo_j7_sample_t *s);

/* Registers the source of the J7 sample (production: the safety link, registered at control
 * bring-up). NULL (the default, and every host test that does not register one) means the J7
 * channel is never valid. fn returns false when the sample cannot be read. */
typedef bool (*thermo_j7_provider_fn)(thermo_j7_sample_t *out);
void thermo_channels_set_j7_provider(thermo_j7_provider_fn fn);

/* The single validity rule behind ThermoChannelSnapshot::ok: no SPI failure,
 * a finite temperature, no OPEN/OVUV/TCRANGE fault bit, and -- for a channel in
 * automatic conversion -- age_ms <= MAX31856_CONTROL_MAX_AGE_MS (a never-seen or
 * stale conversion is NOT ok). Pure; exposed for host tests. */
bool thermo_reading_ok(const MAX31856Reading *r);

/* AUDIT_THERMOCOUPLE LOW-1: the zone's combined RAW reading for the safety
 * context frame -- the mean of every channel in `thermo_mask` whose reading has
 * no SPI failure and is not NaN (the frame's long-standing validity rule), so
 * the Pico sees the probe(s) the zone is actually controlled on rather than
 * channel == zone index. *out_valid is false (return NaN) when no masked-in
 * channel is usable. With the default identity mask this equals the single
 * channel's raw reading. readings[] is indexed by .channel, not position. */
float thermo_zone_raw_from_readings(const MAX31856Reading *readings, size_t count,
                                    uint8_t thermo_mask, bool *out_valid);

/* As thermo_zone_raw_from_readings(), but a J7 mask (exactly THERMO_MASK_SAFETY_TC) is answered from the J7 provider
 * under thermo_j7_sample_ok(); invalid or unregistered gives NaN and *out_valid false. For callers that hold only a
 * MAX31856 readings[] (the OTA/non-firmware interlock). */
float thermo_zone_raw_with_j7(const MAX31856Reading *readings, size_t count, uint8_t thermo_mask, bool *out_valid);

/* AUDIT_THERMOCOUPLE LOW-2: zones_config_apply_cal() takes a ZONE index; a
 * per-channel display value may be calibrated only when that zone reads
 * exactly this channel (mask == 1 << channel). Otherwise it is shown raw. */
bool thermo_channel_cal_applies(uint8_t channel, uint8_t zone_thermo_mask);

/* Reads every channel of `bus` (or the sim backend, if enabled -- `bus` may
 * be NULL in that case) into `out`, applying the same
 * `!spi_failed && !isnan(tc_temperature_c) && !fault_bits_bad` filter as
 * every correct call site already used. Channels at or past
 * MAX31856_CHANNEL_COUNT in a reading are ignored. `out` is fully
 * initialized (NAN/false) even when the bus is not usable, so a caller
 * never needs to zero it first. Takes no module lock (s_exec.lock/s_at.lock)
 * of its own; the producers it calls take only their own leaf locks
 * (each MAX31856 channel's own ch->lock, up to MAX31856_LOCK_TIMEOUT_MS
 * apiece; sim_backend's s_sim.lock), exactly as
 * before this extraction. Performs no I/O beyond the one bus scan -- must be
 * called BEFORE taking any module lock, never while holding one. */
void thermo_channels_read(MAX31856BusClass *bus, ThermoChannelSnapshot *out);
/* tcdrop (M3): the live, un-held readings WITHOUT touching the hold bank. Every start gate (does a thermocouple work right now?)
 * reads through this, never through thermo_channels_read(), so a thermocouple that dropped a moment ago is never masked into a start. */
void thermo_channels_read_live(MAX31856BusClass *bus, ThermoChannelSnapshot *out);
/* tcdrop: run-start variant -- clears the reading hold (and its per-run counters) and returns the live, un-held readings. */
void thermo_channels_read_start(MAX31856BusClass *bus, ThermoChannelSnapshot *out);

#ifdef __cplusplus
}
#endif

#endif // THERMO_CHANNEL_READ_H
