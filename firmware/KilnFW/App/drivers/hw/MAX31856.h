// MAX31856 precision thermocouple-to-digital converter driver (SPI).
//
// Three of these live on the thermocouple daughterboard (U2/U3/U4) and reach
// the ESP32-S3 through J6: one shared SPI bus (SCLK 12 / MOSI 11 / MISO 13)
// with a per-part chip select on GPIO14/17/18, and a per-part ~FAULT output on
// GPIO38/47/48. See docs/HARDWARE.md -- it is the authority on the wiring, and
// App/drivers/hw/settings.h turns those numbers into the THERMO_* macros this
// driver's start-up helper uses.
//
// The shape of this driver follows from the shape of the hardware:
//
//   - ONE MAX31856BusClass owns the SPI bus and the spi_owner_t worker task
//     that serializes every transfer on it. All three parts share it, so all
//     three share one FIFO-ordered queue and can never talk over each other.
//   - THREE MAX31856Class instances, one per part, each holding its own
//     spi_device_handle_t (so each gets its own device config on the shared
//     bus), its own ~CS and ~FAULT GPIO, its own channel index, its own
//     register shadows and its own mutex.
//
// Everything goes through spi_owner_transfer(); this driver never calls
// spi_device_transmit() itself. That is what keeps the display (a fourth
// device on the same bus, at a different mode and a much higher clock) from
// interleaving a transaction into the middle of one of ours.
//
// ~DRDY IS NOT VISIBLE FROM HERE. On this board each part's ~DRDY lands on the
// SX1509 I/O expander (IO8/IO9/IO10), not on a GPIO, so this driver cannot
// sample it without owning an I2C device it has no business owning. Instead it
// accepts an optional callback (MAX31856_set_drdy_provider) that whoever does
// own the expander can install; with no provider installed the driver falls
// back to a conservative elapsed-time heuristic for the "is this reading
// stale" flag. See MAX31856_drdy_provider_t below for exactly what each mode
// can and cannot promise.
//
// Datasheet references throughout name the registers as the datasheet does
// (CR0, CR1, MASK, CJHF/CJLF, LTHFTH/L, LTLFTH/L, CJTO, CJTH/CJTL,
// LTCBH/M/L, SR) -- see datasheets/ThermocoupleBoard_Sensor_Temperature/
// MAX31856.pdf, "Internal Registers" (Table 6) onward.
#ifndef MAX31856_H
#define MAX31856_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/spi_master.h" /* spi_host_device_t only -- transfers go through hal_spi.h now */
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal_spi.h"
#include "max31856_codec.h"
#include "uart_task_ids.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Number of parts on the daughterboard. Deliberately the same symbol the wire
 * protocol uses (uart_task_ids.h) rather than a second 3 that could drift. */
#define MAX31856_CHANNEL_COUNT THERMO_CHANNEL_COUNT

/* --- Register addresses (datasheet Table 6, "Register Memory Map") ---
 * Read at 0Xh, write at 8Xh: "The registers are accessed using the 0Xh
 * addresses for reads and the 8Xh addresses for writes." MAX31856_WRITE_ADDR()
 * is that +0x80. The address auto-increments while ~CS stays low, which is
 * what makes the burst read in MAX31856_read() a single transaction. */
#define MAX31856_REG_CR0     0x00u /* config 0: CMODE/1SHOT/OCFAULT/CJ/FAULT/FAULTCLR/50-60Hz */
#define MAX31856_REG_CR1     0x01u /* config 1: AVGSEL[2:0], TC TYPE[3:0] */
#define MAX31856_REG_MASK    0x02u /* fault mask -- which faults may drive ~FAULT */
#define MAX31856_REG_CJHF    0x03u /* cold-junction high fault threshold, int8, 1 degC/LSB */
#define MAX31856_REG_CJLF    0x04u /* cold-junction low fault threshold,  int8, 1 degC/LSB */
#define MAX31856_REG_LTHFTH  0x05u /* linearized TC high threshold MSB, int16, 0.0625 degC/LSB */
#define MAX31856_REG_LTHFTL  0x06u
#define MAX31856_REG_LTLFTH  0x07u /* linearized TC low threshold MSB */
#define MAX31856_REG_LTLFTL  0x08u
#define MAX31856_REG_CJTO    0x09u /* cold-junction offset, int8, 0.0625 degC/LSB */
#define MAX31856_REG_CJTH    0x0Au /* cold-junction temperature MSB */
#define MAX31856_REG_CJTL    0x0Bu /* cold-junction temperature LSB */
#define MAX31856_REG_LTCBH   0x0Cu /* linearized TC temperature, byte 2 (MSB) */
#define MAX31856_REG_LTCBM   0x0Du /* byte 1 */
#define MAX31856_REG_LTCBL   0x0Eu /* byte 0 (LSB); low 5 bits unused */
#define MAX31856_REG_SR      0x0Fu /* fault status */
#define MAX31856_REG_COUNT   0x10u

#define MAX31856_WRITE_ADDR(reg) ((uint8_t)((reg) | 0x80u))

/* Longest burst the debug READ_REG subcommand allows (uart_task_ids.h caps
 * len at 16, which is also the whole register map). */
#define MAX31856_MAX_BURST_LEN 16u

/* --- CR0 bits (datasheet "Register 00h/80h: Configuration 0 Register") --- */
#define MAX31856_CR0_CMODE     0x80u /* 1 = automatic conversion (~100ms), 0 = normally off */
#define MAX31856_CR0_ONESHOT   0x40u /* self-clearing; conversion starts when ~CS rises */
#define MAX31856_CR0_OCFAULT1  0x20u
#define MAX31856_CR0_OCFAULT0  0x10u
#define MAX31856_CR0_CJ_DISABLE 0x08u /* 1 = internal cold-junction sensor off */
#define MAX31856_CR0_FAULT_INT 0x04u /* 0 = comparator mode (default), 1 = interrupt mode */
#define MAX31856_CR0_FAULTCLR  0x02u /* self-clearing; no effect in comparator mode */
#define MAX31856_CR0_FILTER_50HZ 0x01u /* 0 = reject 60Hz, 1 = reject 50Hz */

/* CR0.OCFAULT[1:0] -- open-circuit detection timing (datasheet Table 4). The
 * detection cost depends on the source resistance of the thermocouple loop;
 * MODE1 is right for the <5k thermocouples this kiln uses and adds ~13ms to a
 * conversion with the cold-junction sensor enabled. */
#define MAX31856_OC_DISABLED 0x00u
#define MAX31856_OC_MODE1    0x01u /* Rs < 5k */
#define MAX31856_OC_MODE2    0x02u /* 5k < Rs < 40k, time constant < 2ms */
#define MAX31856_OC_MODE3    0x03u /* 5k < Rs < 40k, time constant > 2ms */

/* --- MASK register bits (datasheet "Register 02h/82h") ---
 * A 1 MASKS the fault, i.e. stops it driving the ~FAULT pin; the bit still
 * shows up in SR either way. Factory default is FFh (everything masked, so
 * ~FAULT never asserts), which would make the three ~FAULT GPIOs on this board
 * useless -- hence MAX31856_DEFAULT_FAULT_MASK below. */
#define MAX31856_MASK_OPEN    0x01u
#define MAX31856_MASK_OVUV    0x02u
#define MAX31856_MASK_TCLOW   0x04u
#define MAX31856_MASK_TCHIGH  0x08u
#define MAX31856_MASK_CJLOW   0x10u
#define MAX31856_MASK_CJHIGH  0x20u
#define MAX31856_MASK_ALL     0x3Fu /* bits 7:6 are reserved */

/* --- SR (fault status, 0Fh) bits ---
 * SR shares its low 6 bit positions/names with the MASK register above
 * (OPEN/OVUV/TCLOW/TCHIGH/CJLOW/CJHIGH) -- MAX31856_MASK_* may be read
 * directly against MAX31856Reading::fault_status for those six. SR has two
 * bits MASK does not: TCRANGE (0x40) and CJRANGE (0x80), "Register 0Fh: Fault
 * Status Register" in the datasheet -- these can never be masked off ~FAULT,
 * since MASK (02h) only has bits for the low six. No existing #define covered
 * them before this; added here so a fault-status reader (e.g.
 * ui_page_thermo_faults.c) can name all eight bits instead of six named ones
 * plus two bare hex literals. */
#define MAX31856_FAULT_TCRANGE 0x40u
#define MAX31856_FAULT_CJRANGE 0x80u

/* What MAX31856_start_all writes into MASK: open-circuit and over/undervoltage
 * unmasked (a broken thermocouple or a miswired input is exactly what the
 * ~FAULT line exists to report, and neither is a threshold the operator
 * configured), the four threshold faults left masked until somebody actually
 * sets thresholds -- they power up at full scale, so unmasking them would only
 * ever produce false quiet, and once set they are better handled by the
 * control loop reading SR than by an edge on a shared-ish GPIO. */
#define MAX31856_DEFAULT_FAULT_MASK \
    ((uint8_t)(MAX31856_MASK_ALL & ~(MAX31856_MASK_OPEN | MAX31856_MASK_OVUV)))

/* --- Fixed-point scales (datasheet register bit-weight tables) ---
 * MAX31856_TC_THRESHOLD_C_PER_LSB, MAX31856_CJ_TEMP_C_PER_LSB and
 * MAX31856_TC_TEMP_C_PER_LSB live in max31856_codec.h (included above),
 * alongside the decode/encode functions that use them -- see that header for
 * why the split. CJTO's offset scale below is not part of that codec (it is
 * a plain int8, not one of the three fixed-point conversions moved out) so it
 * stays here with everything else this header owns. */
/* CJTO: sign + 2^2..2^-4 => 1/16 degC per LSB, so +-8 degC of range. */
#define MAX31856_CJ_OFFSET_C_PER_LSB    0.0625f
#define MAX31856_CJ_OFFSET_MIN_C        (-8.0f)
#define MAX31856_CJ_OFFSET_MAX_C        (7.9375f)

/* Optional hook for observing ~DRDY, which on this board is an SX1509 pin and
 * so is unreachable from this driver (see the file header). Return true if
 * *out_asserted was filled in (true = ~DRDY low = a conversion result the
 * driver has not read yet); return false if the state is unknown -- an I2C
 * error, the expander not started yet -- and the driver will fall back to its
 * elapsed-time heuristic rather than guessing.
 *
 * Called from whatever task calls MAX31856_read(), with that channel's mutex
 * held, so it must not call back into this driver. */
typedef bool (*MAX31856_drdy_provider_t)(uint8_t channel, bool *out_asserted, void *ctx);

/* Everything CR0/CR1 hold that a caller might reasonably want to choose.
 * MAX31856_config_default() fills this with the kiln's settings; the UART
 * bridge's CONFIG_CHANNEL only carries the first four fields, which is what
 * MAX31856_config_channel() exists for. */
typedef struct {
    uint8_t tc_type;             /* CR1.TC[3:0]     -- THERMO_TC_* */
    uint8_t avg_mode;            /* CR1.AVGSEL[2:0] -- THERMO_AVG_* */
    bool filter_50hz;            /* CR0.50/60Hz: false = reject 60Hz */
    bool auto_convert;           /* CR0.CMODE: true = continuous ~100ms conversions */
    uint8_t oc_detect;           /* CR0.OCFAULT[1:0] -- MAX31856_OC_* */
    bool cj_sensor_disabled;     /* CR0.CJ: true only if feeding CJ from elsewhere */
    bool interrupt_fault_mode;   /* CR0.FAULT: false = comparator (self-clearing) mode */
} MAX31856Config;

/* One channel's worth of measurement, laid out to make the UART bridge's
 * 12-byte-per-channel READ record a straight copy.
 *
 * The failure contract matters more than the happy path: if the SPI transfer
 * failed, both temperatures are NaN and spi_failed is true. They are never
 * zero and never the previous reading -- a stale-but-plausible number from a
 * kiln thermocouple is how elements get left on.
 *
 * The same rule applies to a transfer that succeeded but carried a number the
 * part itself says is meaningless: with OPEN, OVUV or TCRANGE set in
 * fault_status the hot-junction register still holds a plausible temperature
 * (open input bias, a pre-fault value frozen when conversions were suspended,
 * or a reading past the linearization range), so tc_temperature_c is reported
 * as NaN with fault_status saying why. CJRANGE does the same to
 * cj_temperature_c -- AND to tc_temperature_c (2026-08-27 fix): LTCB is the
 * LINEARIZED, cold-junction-COMPENSATED hot-junction temperature, computed in
 * hardware from whatever the cold junction measured, fault or not, so an
 * out-of-range cold junction taints the hot-junction number by an unknown
 * compensation error rather than leaving it merely stale. A plausible WRONG
 * number is worse than a NaN here -- every consumer already handles an
 * invalid reading, none can detect a quietly wrong one -- so CJRANGE NaNs
 * both temperatures, not just its own. See max31856_codec.h's
 * max31856_fault_invalidates_tc()/_cj(), which this contract is now pinned
 * to. spi_failed stays false in all of these cases -- the bus worked, the
 * sensor did not. */
typedef struct {
    uint8_t channel;
    float tc_temperature_c;   /* linearized, cold-junction-compensated; NaN if invalid */
    /* Whatever CJTH:CJTL holds, which is the value the part actually used for
     * compensation: the internal sensor's reading plus CJTO, or -- if the
     * internal sensor was disabled -- the last value written there. NaN only
     * when the read failed. */
    float cj_temperature_c;
    uint8_t fault_status;     /* SR register, THERMO_FAULT_* bits */
    bool fault_pin_asserted;  /* ~FAULT GPIO is low right now */
    bool spi_failed;          /* the transfer failed; both temperatures are NaN */
    bool stale;               /* no new conversion since the previous read (see below) */
    /* Milliseconds since this channel last produced a usable conversion (a
     * new result, read successfully, with a non-NaN hot-junction
     * temperature). MAX31856_READING_AGE_UNKNOWN when this driver has never
     * seen one for this channel, or when the reading was fabricated by a
     * layer that has no such history (a failed thermo_owner command).
     *
     * This is the number a USER-FACING layer should judge freshness by --
     * see KILN_TEMP_STALE_AGE_MS below. */
    uint32_t age_ms;
    /* True when the channel is in automatic (CMODE) conversion, i.e. a healthy
     * part produces a new result every MAX31856_conversion_time_ms(). Control
     * consumers apply MAX31856_CONTROL_MAX_AGE_MS only when this is set: a
     * normally-off/one-shot channel legitimately goes without new results. */
    bool continuous;
    /* j7ride (protocol 20): true conversion counter of this channel, u8, wraps. Advances once per converter
     * conversion this driver actually consumed, judged by the hardware ~DRDY line only (a usable, non-NaN result
     * seen with DRDY asserted). Without a DRDY provider it never advances: the timing fallback cannot prove a
     * new conversion exists. Fits the struct's tail padding (sizeof unchanged). */
    uint8_t conv_count;
} MAX31856Reading;

/* "No new conversion this poll" vs "this number is too old to trust" are two
 * different questions and the driver only answers the first one.
 *
 * MAX31856Reading::stale is the first: it is true whenever the caller polled
 * faster than the part converts (or, with a DRDY provider, whenever ~DRDY
 * says there is nothing new). That is honest and useful INSIDE the firmware
 * -- safety_link.c uses it to count real conversions -- but it says nothing
 * about the value's usefulness: a temperature from 200 ms ago is perfectly
 * good and still gets stale = true.
 *
 * MAX31856Reading::age_ms is the second. Every user-facing surface (the web
 * /api/status JSON, the LCD pages, the UART status record the PC tools show)
 * must call a reading stale only when age_ms exceeds this single shared
 * threshold, so the three UIs always agree with each other. 10 s is a few
 * times the slowest configured conversion, so a healthy kiln never trips it
 * and a genuinely wedged sensor trips it quickly. */
#define KILN_TEMP_STALE_AGE_MS 10000u

/* CONTROL's freshness bound (AUDIT_THERMOCOUPLE MED-1), deliberately much
 * tighter than the UI's KILN_TEMP_STALE_AGE_MS. A continuously converting
 * part yields a result every 100 ms (one sample) up to 410 ms (50 Hz, 16
 * samples, the slowest steady-state figure here), and the first conversion
 * after a reconfigure takes up to 785 ms (one-shot timing, 16 samples,
 * 50 Hz). 3 s is > 3.8x the slowest of those, so a healthy channel never
 * trips it, while a part that has power-on-reset into normally-off mode (and
 * therefore reports a frozen number forever) is rejected within 3 s instead of
 * open-loop heating for the dashboard's 10 s or longer. age_ms only advances
 * on a fresh, non-NaN conversion, so a reader polling slower than the part
 * converts is not penalized. */
#define MAX31856_CONTROL_MAX_AGE_MS 3000u

/* How often MAX31856_live_check() actually reads CR0/CR1/MASK back. The
 * freshness bound above already makes a reset part read invalid within 3 s;
 * this interval only bounds how long the channel then stays invalid before the
 * part is reconfigured. 5 s costs one 4-byte SPI burst per channel per 5 s. */
#define MAX31856_LIVE_CHECK_INTERVAL_MS 5000u

/* After a first mismatching read-back the check repeats this soon; only a
 * second consecutive mismatch reconfigures the part (one corrupted SPI read
 * must not cost a >=785 ms invalid window). */
#define MAX31856_LIVE_RECHECK_MS 100u

/* age_ms when no good conversion has ever been seen -- deliberately far past
 * KILN_TEMP_STALE_AGE_MS so "never read" and "too old" need no special case
 * at the UI layer. */
#define MAX31856_READING_AGE_UNKNOWN UINT32_MAX

typedef struct MAX31856Class MAX31856Class;

/* The shared bus: SPI host, the serializing owner task, and the registry of
 * channels attached to it (so the UART bridge can go from a channel number on
 * the wire to a driver instance without keeping its own array). */
typedef struct {
    spi_host_device_t host;
    /* HAL Phase 1b (2026-09-05): the shared owner task/queue/slot-pool that
     * used to be a raw spi_owner_t here now lives behind hal_spi.h -- this
     * is a hal_spi_bus_t (opaque storage over esp_spi_owner.c's spi_owner_t
     * on the ESP backend, see firmware/hwAbstraction/esp/spi/hal_spi_esp.c).
     * bus_owned/owner_initialized folded away with it: hal_spi_bus_init()'s
     * own ALREADY_INIT handling and hal_spi_bus_deinit()'s "never call
     * spi_bus_free(), a sibling hal_spi_bus_t may share this host" rule
     * (interface/hal_spi.h) now own that bookkeeping. */
    hal_spi_bus_t hal_bus;
    bool initialized;
    MAX31856Class *channels[MAX31856_CHANNEL_COUNT];
    MAX31856_drdy_provider_t drdy_provider;
    void *drdy_ctx;
} MAX31856BusClass;

struct MAX31856Class {
    MAX31856BusClass *bus;
    /* HAL Phase 1b: was a raw spi_device_handle_t; every transfer now goes
     * through hal_spi_transfer_polling()/hal_spi.h instead of
     * spi_owner_transfer_polling() directly. */
    hal_spi_device_t dev;
    int cs_gpio;
    int fault_gpio;          /* -1 if this channel's ~FAULT is not wired */

    /* ZR-40: every byte-sized member packed together (no padding between).
     * dev_attached: hal_spi_device_t has no NULL sentinel (opaque backend
     * storage), so this means "hal_spi_device_attach() has succeeded for this
     * channel and never been undone". channel is 0..2 as used on the wire.
     * Register shadows: CR0/CR1 are read-modify-written constantly and the
     * part has no partial write, so the driver remembers what it last wrote;
     * MASK is shadowed for the READ_FAULTS reply. result_pending/next_result_due_tick
     * below: a conversion is on its way. has_good_result: a usable conversion
     * has been got (last_good_tick). cfg_unconfirmed (ZR-24): a configure step
     * failed or a repair is pending; the part may hold a different CR0/CR1
     * than the shadows (never sets has_good_result, refuses one-shot, forces
     * live_check). discard_active (ZR-30/36): a conversion started under the
     * OLD configuration may still complete; reads before discard_until_tick
     * and the first read at/after it are stale. repair_fail_count (ZR-32):
     * consecutive failed repairs, bounded cycle 3..14 once >= 3 (the live_check match-path
     * read failure saturates at 14 instead of cycling) (backoff =
     * count >= 3, see MAX31856_REPAIR_FAST_TRIES). live_armed: false until
     * the first live_check. live_suspect: one unconfirmed mismatch seen.
     * logged_fault_status: last SR value that produced a WARN. */
    uint8_t channel;
    uint8_t cr0_shadow;
    uint8_t cr1_shadow;
    uint8_t mask_shadow;
    uint8_t repair_fail_count;
    uint8_t logged_fault_status;
    bool dev_attached;
    bool initialized;
    bool result_pending;
    bool has_good_result;
    uint8_t conv_count; /* j7ride: see MAX31856Reading::conv_count */
    bool cfg_unconfirmed;
    bool discard_active;
    bool live_armed;
    bool live_suspect;

    /* Freshness bookkeeping for MAX31856Reading::stale when no DRDY provider
     * is installed -- see MAX31856_read(). result_pending means a conversion
     * has been started (automatic mode running, or a one-shot triggered) whose
     * result has not been read yet; next_result_due_tick is the earliest tick
     * at which that result can possibly exist. FreeRTOS ticks rather than
     * esp_timer microseconds: the numbers involved are >= 100ms, tick
     * resolution is far finer than that, and it keeps this driver's component
     * dependencies to the ones every component already has. */
    TickType_t next_result_due_tick;

    /* Tick of the last conversion this channel actually produced a usable
     * number from, for MAX31856Reading::age_ms. Separate from the two fields
     * above on purpose: those track what is COMING, this tracks what was
     * last GOT. has_good_result is false until the first one. */
    TickType_t discard_until_tick;
    TickType_t last_good_tick;

    uint32_t live_next_due_ms;
    uint32_t live_mismatch_count; /* cumulative CR0/CR1/MASK mismatches seen */

    SemaphoreHandle_t lock; /* guards the shadows and any multi-transfer sequence */
};

/* --- Bring-up ---------------------------------------------------------- */

/* Single-call bootstrap for app_main, in the same spirit as SX1509_start() and
 * ILI9488_start():
 *
 *   static MAX31856BusClass thermo_bus;
 *   static MAX31856Class thermo_ch[MAX31856_CHANNEL_COUNT];
 *   MAX31856_start_all(&thermo_bus, thermo_ch, &ctx->shared_spi_bus);
 *
 * Adopts `shared_bus` (must already be live -- main_boot_early.c calls
 * hal_spi_bus_init() on it, sized for the display, BEFORE this runs; see
 * MAX31856_bus_adopt()'s doc comment for why this driver no longer brings
 * the host up itself) via MAX31856_bus_adopt(), attaches all three channels
 * at the THERMO_CSn / THERMO_FAULTn pins, applies MAX31856_config_default()
 * to each, and verifies each part by reading CR1 back. Channels that fail
 * are logged as errors and left un-initialized; the others still work,
 * because losing one thermocouple is not a reason to have no thermocouples.
 * Returns ESP_OK only if all three came up, otherwise the last error (the
 * caller is expected to log and carry on, not to abort boot).
 *
 * `channels` must point at MAX31856_CHANNEL_COUNT structs that outlive the
 * driver -- statics, like the rest of this codebase; nothing here is
 * heap-allocated after init. */
esp_err_t MAX31856_start_all(MAX31856BusClass *bus, MAX31856Class *channels,
                             hal_spi_bus_t *shared_bus);

/* Brings up the SPI bus and the owner task. 2026-09-06: no longer tolerant
 * of an already-open host -- see hal_spi_bus_init()'s own doc comment
 * (interface/hal_spi.h) for why the old "some other driver already
 * initialized this host, reuse it" recovery was removed. On the KilnFW
 * shared thermo/display bus, main_boot_early.c is the one that calls
 * hal_spi_bus_init() (with the display's larger config) BEFORE this driver
 * ever runs -- MAX31856_start_all() must use MAX31856_bus_adopt() below on
 * that already-created bus, not this function, in that situation. This
 * function is for a caller that owns the bus outright (host tests;
 * hardware where nothing else shares the SPI host). */
esp_err_t MAX31856_bus_init(MAX31856BusClass *bus,
                            spi_host_device_t host,
                            int sclk_gpio,
                            int mosi_gpio,
                            int miso_gpio);

/* Adopts an already-initialized shared bus (`existing`, e.g.
 * main_boot_early.c's ctx->shared_spi_bus) instead of calling
 * hal_spi_bus_init() -- see that function's doc comment above and
 * hal_spi_bus_adopt()'s own comment (interface/hal_spi.h) for why. `bus`
 * never owns the underlying host peripheral/owner task afterward:
 * MAX31856_bus_deinit() on it tears down only this instance's own
 * bookkeeping, never `existing`'s. */
esp_err_t MAX31856_bus_adopt(MAX31856BusClass *bus,
                             spi_host_device_t host,
                             hal_spi_bus_t *existing);
esp_err_t MAX31856_bus_deinit(MAX31856BusClass *bus);

/* Attaches one part to an initialized bus: adds an SPI device (mode 1, MSB
 * first, THERMO_SPI_CLOCK_HZ -- capped at 4 MHz, not merely defaulted there;
 * MAX31856.c explains why), drives ~CS high, configures ~FAULT as an
 * input with the internal pull-up (the daughterboard's ~FAULT is an open-drain
 * output, so nothing else pulls it up), and seeds the register shadows from
 * the part's power-on defaults. Does not write any register -- call
 * MAX31856_configure() (or let MAX31856_start_all do it) for that.
 *
 * fault_gpio may be -1 to say "not wired"; then fault_pin_asserted is always
 * reported false. */
esp_err_t MAX31856_init(MAX31856Class *ch,
                        MAX31856BusClass *bus,
                        uint8_t channel,
                        int cs_gpio,
                        int fault_gpio);
esp_err_t MAX31856_deinit(MAX31856Class *ch);

/* Channel lookup for the UART bridge: NULL for an out-of-range index or a
 * channel that never came up, which is exactly the "report this channel as
 * failed" case. */
MAX31856Class *MAX31856_bus_channel(MAX31856BusClass *bus, uint8_t channel);

/* Operator-visible surface for spi_owner_t::wedged (opus review, commit
 * f3a1600, G2b): true once the shared SPI owner this bus and the display
 * both transfer through has given up on a transfer and latched wedged --
 * see esp_spi_owner.h. Every channel on this bus (and the display, on the
 * caller's side of the shared owner) is dead the moment this reads true;
 * false if `bus` is NULL or was never initialized. dashboard_http.c reads
 * this into /api/status, and main_page.html's renderSpiWedged() (opus
 * review, commit 9fc55d9, M4) renders it as a prominent solid-fill banner on
 * every page load -- so a wedged bus is finally visible somewhere an
 * operator actually looks, instead of two silent ESP_LOGE lines or a raw
 * JSON field nothing ever consumed. */
bool MAX31856_bus_spi_wedged(const MAX31856BusClass *bus);

/* Installs (or, with fn = NULL, removes) the ~DRDY observer described above.
 * Affects every channel on the bus. */
esp_err_t MAX31856_set_drdy_provider(MAX31856BusClass *bus,
                                     MAX31856_drdy_provider_t fn,
                                     void *ctx);

/* --- Configuration ----------------------------------------------------- */

/* Type K, one sample, 60Hz rejection, open-circuit detection mode 1,
 * comparator fault mode, and automatic conversion iff
 * CONFIG_KILNCTL_THERMO_DEFAULT_AUTO_CONVERT. */
void MAX31856_config_default(MAX31856Config *cfg);

/* Rewrites CR0 and CR1. Two datasheet constraints are handled here rather than
 * being pushed onto the caller:
 *   - "Change the notch frequency only while in the Normally Off mode" (CR0
 *     50/60Hz bit), and
 *   - "The Thermocouple Voltage Conversion Averaging Mode settings should not
 *     be changed while conversions are taking place" (CR1 AVGSEL).
 * so this always writes CR0 with CMODE = 0 first, then CR1, then CR0 again
 * with the requested CMODE -- i.e. it stops conversions, reconfigures, and
 * restores the conversion mode, regardless of which fields actually changed. */
esp_err_t MAX31856_configure(MAX31856Class *ch, const MAX31856Config *cfg);

/* Exactly the four fields the wire's CONFIG_CHANNEL subcommand carries, over
 * MAX31856_config_default() for the rest. */
esp_err_t MAX31856_config_channel(MAX31856Class *ch,
                                  uint8_t tc_type,
                                  uint8_t avg_mode,
                                  bool filter_50hz,
                                  bool auto_convert);

/* Reconstructs the current configuration from the CR0/CR1 shadows. */
esp_err_t MAX31856_get_config(MAX31856Class *ch, MAX31856Config *out_cfg);

/* CR0.CMODE only. Cheaper than a full reconfigure and safe at any time (unlike
 * the filter and averaging bits). */
esp_err_t MAX31856_set_conversion_mode(MAX31856Class *ch, bool automatic);

/* Thermocouple thresholds in degC (rounded to the part's 0.0625 degC/LSB and
 * clamped to the int16 range) and cold-junction thresholds in whole degC
 * (CJHF/CJLF are plain int8, 1 degC/LSB). Writes each pair as one
 * auto-incrementing burst. */
esp_err_t MAX31856_set_thresholds(MAX31856Class *ch,
                                  float tc_high_c,
                                  float tc_low_c,
                                  int8_t cj_high_c,
                                  int8_t cj_low_c);

/* CJTO, in degC. Values outside +-8 degC are clamped (with a warning) rather
 * than rejected, since the register simply cannot express them. */
esp_err_t MAX31856_set_cj_offset(MAX31856Class *ch, float offset_c);

/* Which faults are allowed to drive the ~FAULT pin -- MAX31856_MASK_* bits,
 * 1 = masked. Does not affect SR. */
esp_err_t MAX31856_set_fault_mask(MAX31856Class *ch, uint8_t mask);

/* --- Measurement ------------------------------------------------------- */

/* Sets CR0.1SHOT. The part starts the conversion when ~CS rises at the end of
 * this transaction and clears the bit itself; the result is not returned here.
 * Poll MAX31856_read() after MAX31856_conversion_time_ms(). Allowed in
 * automatic mode, but its dummy read discards an unread continuous result, so
 * the next read is stale. Returns ESP_ERR_NOT_FINISHED inside the discard
 * window (retry in < 1 s) and ESP_ERR_INVALID_STATE when the configuration is
 * unconfirmed or the channel is not ready. */
esp_err_t MAX31856_trigger_one_shot(MAX31856Class *ch);

/* One burst read of CJTH..SR (0x0A..0x0F, six registers, one transaction) ->
 * cold-junction temperature, linearized thermocouple temperature and fault
 * status. Always fills *out, including on failure (NaN temperatures with
 * spi_failed set), so a caller serializing to the wire never has to invent a
 * value. Returns the SPI error as well.
 *
 * Open-circuit / over-under-voltage / out-of-range faults are logged at WARN
 * with the channel number, once per change of SR rather than once per call.
 *
 * The `stale` flag: with a DRDY provider installed it is the truth -- ~DRDY low
 * means a result this driver has not read yet (and reading CJTH/CJTL here
 * releases it high again). Without one it is a conservative estimate from the
 * elapsed time since the last read versus the configured conversion time, so
 * it can only ever say "too soon for this to be new", never detect a part that
 * has silently stopped converting. */
esp_err_t MAX31856_read(MAX31856Class *ch, MAX31856Reading *out);

/* Reads every initialized channel on the bus into out[0..count-1]; channels
 * that are not initialized are skipped, not faked. Returns the first error
 * encountered (the corresponding entry still carries spi_failed/NaN). */
esp_err_t MAX31856_read_all(MAX31856BusClass *bus,
                            MAX31856Reading *out,
                            size_t max_readings,
                            size_t *out_count);

/* HW_ABSTRACTION.md "Still open": one full read-all-channels cycle's SPI
 * latency, measured inside MAX31856_read_all() itself -- see that function's
 * definition comment (MAX31856.c) for scope and thread-safety. count == 0
 * means "never called yet"; min_us/mean_us are only meaningful once count > 0
 * (both read back 0 until then). Any out-param may be NULL. */
void MAX31856_get_read_all_stats(uint32_t *last_us, uint32_t *min_us, uint32_t *max_us,
                                 uint32_t *count, uint32_t *mean_us);

/* SR and the MASK shadow, for the READ_FAULTS reply. Either pointer may be
 * NULL. */
esp_err_t MAX31856_read_faults(MAX31856Class *ch, uint8_t *out_sr, uint8_t *out_mask);

/* Pulses CR0.FAULTCLR. Per the datasheet this "has no effect in comparator
 * mode" -- the mode this driver uses by default, where the fault bits track
 * the condition and clear themselves. Kept because the wire contract has the
 * subcommand and because interrupt mode is selectable. */
esp_err_t MAX31856_clear_faults(MAX31856Class *ch);

/* Current level of the ~FAULT GPIO: true when asserted (low). False if this
 * channel has no ~FAULT pin. Does not touch SPI. */
bool MAX31856_fault_pin_asserted(const MAX31856Class *ch);

/* How long the currently configured conversion takes, in ms -- tCONV plus the
 * averaging adder, from the datasheet's CR1.AVGSEL notes. one_shot selects the
 * (longer) 1-shot / first-auto-conversion figure over the steady-state
 * automatic one. Useful for pacing a poll loop or waiting out a one-shot. */
uint32_t MAX31856_conversion_time_ms(MAX31856Class *ch, bool one_shot);

/* Periodic configuration read-back (AUDIT_THERMOCOUPLE MED-1; modeled on
 * SaftyFW's max31856_live_check.c). A MAX31856 that power-on-resets mid-run
 * reverts to CR0 = 00h (normally off), MASK = FFh and stops converting, while
 * this driver's shadows still describe the old configuration. Call with a
 * monotonic millisecond clock; the first call per channel only arms the
 * cadence, later calls do nothing until MAX31856_LIVE_CHECK_INTERVAL_MS has
 * elapsed. When due it reads CR0/CR1/MASK in one burst and compares them with
 * the shadows (self-clearing CR0 bits and the reserved MASK bits ignored). On
 * a mismatch it rewrites the shadowed configuration (stop, CR1, MASK, CR0
 * restored) and clears the channel's "good result" history, so readings carry
 * age_ms = MAX31856_READING_AGE_UNKNOWN (and control treats them as not ok)
 * until a fresh post-reconfigure conversion arrives. Holds only this
 * channel's leaf lock, never a caller's module lock. An SPI error on the
 * read-back is not a mismatch (the read path reports it). */
typedef enum {
    MAX31856_LIVE_NOT_DUE = 0,
    MAX31856_LIVE_OK,
    MAX31856_LIVE_RECONFIGURED,
    MAX31856_LIVE_RECONFIG_FAILED,
    MAX31856_LIVE_SPI_ERROR,
    MAX31856_LIVE_SUSPECT, /* first mismatch, unconfirmed: nothing was changed */
} MAX31856LiveCheckResult;
MAX31856LiveCheckResult MAX31856_live_check(MAX31856Class *ch, uint32_t now_ms);

/* --- Raw register access (the wire's debug subcommands) ---------------- */

/* Burst read of `len` (1..MAX31856_MAX_BURST_LEN) registers starting at `reg`,
 * relying on the part's address auto-increment. `reg` is the read (0Xh)
 * address; do not pre-set the 0x80 write bit. */
esp_err_t MAX31856_read_reg(MAX31856Class *ch, uint8_t reg, uint8_t *buf, size_t len);

/* Single register write. `reg` is the read (0Xh) address; the 0x80 write bit
 * is added here. Writing CR0/CR1/MASK through this path updates the matching
 * shadow, so a debug poke can't desynchronize the driver from the part.
 * ZR-54: a CR0 change other than ONESHOT (CMODE included) or a CR1 change
 * always opens the discard window, clears has_good_result and drains a
 * latched result; a drain failure sets cfg_unconfirmed. Identical writes do
 * nothing extra.
 * ZR-55: a failed CR0/CR1 write may still have reached the chip, so it also
 * opens the window (old shadows vs the intended value), clears has_good_result
 * and sets cfg_unconfirmed; live_check repairs to the shadow.
 * ZR-56: a CR0 write with ONESHOT plus a config change starts a one-shot that
 * latches inside the new window; that result is always discarded (stale), one
 * valid reading is lost. Safe by design. */
esp_err_t MAX31856_write_reg(MAX31856Class *ch, uint8_t reg, uint8_t value);

/* ZR-43/48: discard-window length in ticks: ms rounded up to whole ticks plus one
 * (the current tick is partly gone). Period is a parameter so host tests can
 * exercise rounding with a period other than 1 ms. */
static inline uint32_t max31856_discard_ticks(uint32_t ms, uint32_t tick_period_ms)
{
    return (ms + tick_period_ms - 1u) / tick_period_ms + 1u;
}

#ifdef __cplusplus
}
#endif

#endif // MAX31856_H
