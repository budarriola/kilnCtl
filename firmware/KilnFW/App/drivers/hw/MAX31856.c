#include "MAX31856.h"

#include <math.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "hal_time.h"
#include "max31856_codec.h"
#include "settings.h"

static const char *TAG = "MAX31856";

/* HAL Phase 1b (2026-09-05): this driver's public API is esp_err_t
 * end-to-end (thermo_owner.c and everything above it branches on ESP_ERR_*
 * values today), but transfers now go through hal_spi.h, which returns
 * hal_status_t. Rather than widen this driver's whole return-type surface
 * (a change that would ripple into thermo_owner.c and beyond, well past the
 * SPI-arbiter duplication this migration exists to fix), this narrow
 * translation preserves the exact esp_err_t values every call site here
 * already returned when talking to spi_owner_transfer_polling() directly:
 * ESP_ERR_INVALID_STATE for both "not ready" and "wedged" (spi_owner_transfer_impl()
 * returned ESP_ERR_INVALID_STATE for both before this migration), ESP_ERR_TIMEOUT,
 * ESP_ERR_NO_MEM, ESP_ERR_INVALID_ARG unchanged. */
static esp_err_t max31856_hal_to_esp_err(hal_status_t status)
{
    switch (status) {
        case HAL_OK:           return ESP_OK;
        case HAL_TIMEOUT:      return ESP_ERR_TIMEOUT;
        case HAL_NO_MEM:       return ESP_ERR_NO_MEM;
        case HAL_INVALID_ARG:  return ESP_ERR_INVALID_ARG;
        case HAL_NOT_READY:    return ESP_ERR_INVALID_STATE;
        case HAL_WEDGED:       return ESP_ERR_INVALID_STATE;
        case HAL_NOT_SUPPORTED: return ESP_ERR_NOT_SUPPORTED;
        default:                return ESP_FAIL;
    }
}

/* SPI mode 1 = CPOL 0 / CPHA 1. The datasheet's Table 5 says the part "auto-
 * matically accommodates either clock polarity by sampling SCLK when CS
 * becomes active", but is unambiguous that "CPHA bit polarity must be set to
 * 1" -- so mode 1 or mode 3, and mode 1 is what the rest of this board's
 * documentation assumes (docs/HARDWARE.md). Data is MSB first, which is the
 * ESP-IDF default (no SPI_DEVICE_BIT_LSBFIRST flag). */
#define MAX31856_SPI_MODE 1

/* The signals cross a ribbon cable and a connector to the daughterboard, so
 * tell the driver to expect some round-trip delay on MISO rather than letting
 * it assume an ideal board and sample too early. THERMO_SPI_CLOCK_HZ is
 * Kconfig-backed and capped at 4 MHz -- see below. */
#define MAX31856_SPI_INPUT_DELAY_NS 50

/* 4 MHz is a ceiling, not a default. The part is rated to 5 MHz, so the limit
 * is not the silicon: it is an owner decision (2026-10-06) -- 4 MHz is ample
 * for the MAX31856 conversion rates and faster SPI is not needed. (The cap
 * was originally set for the SimFW bench fixture, deleted 2026-08-28; that is
 * no longer the reason.)
 *
 * The cap is enforced here as well as by the Kconfig `range`, so a
 * hand-edited sdkconfig cannot slip past menuconfig.
 *
 * This says nothing about DISPLAY_SPI_CLOCK_HZ. The display shares the bus but
 * is a separate spi_device_interface_config_t with its own, much higher clock;
 * it is not constrained by this. */
#define MAX31856_SPI_MAX_CLOCK_HZ 4000000
_Static_assert(THERMO_SPI_CLOCK_HZ <= MAX31856_SPI_MAX_CLOCK_HZ,
               "THERMO_SPI_CLOCK_HZ exceeds the 4 MHz cap (owner decision "
               "2026-10-06: 4 MHz is ample for the MAX31856)");

/* One transaction is at most an address byte plus a 16-register burst. That
 * fits the SPI peripheral's FIFO with room to spare, so the bus is opened with
 * DMA disabled and these can be ordinary stack buffers with no DMA-capable
 * allocation or alignment requirement. */
#define MAX31856_MAX_XFER_LEN (1u + MAX31856_MAX_BURST_LEN)

/* Conversion timing, from the Electrical Characteristics tCONV row and the
 * CR1.AVGSEL notes. The 1-shot numbers are the datasheet's MAX column
 * (155ms/185ms, not the 143/169 typicals) because the only thing this is used
 * for is deciding when a result can possibly exist -- being early there would
 * mean reporting a fresh reading that is actually the previous one. The
 * automatic-mode figure is CR0's "every 100ms (nominal)" with a little margin
 * for the 50Hz case. */
#define MAX31856_TCONV_ONESHOT_60HZ_MS 155u
#define MAX31856_TCONV_ONESHOT_50HZ_MS 185u
#define MAX31856_TCONV_AUTO_60HZ_MS    100u
#define MAX31856_TCONV_AUTO_50HZ_MS    110u
/* Per extra averaged sample: (samples - 1) x 33.33ms/40ms for a 1-shot or the
 * first automatic conversion, x 16.67ms/20ms for subsequent automatic ones.
 * Rounded up to whole ms, again so the estimate never runs early. */
#define MAX31856_AVG_ADDER_ONESHOT_60HZ_MS 34u
#define MAX31856_AVG_ADDER_ONESHOT_50HZ_MS 40u
#define MAX31856_AVG_ADDER_AUTO_60HZ_MS    17u
#define MAX31856_AVG_ADDER_AUTO_50HZ_MS    20u

/* Faults worth a log line: a broken thermocouple, a miswired/overdriven input,
 * or a reading the part itself says is outside the range it can linearize.
 * The four threshold faults are deliberately NOT here -- those are limits the
 * operator asked for, and crossing one is the control loop's news, not a
 * driver warning. */
#define MAX31856_LOGGED_FAULTS \
    ((uint8_t)(THERMO_FAULT_OPEN | THERMO_FAULT_OVUV | THERMO_FAULT_TCRANGE | THERMO_FAULT_CJRANGE))

/* Which faults invalidate tc_temperature_c/cj_temperature_c now lives in
 * max31856_codec.h's max31856_fault_invalidates_tc()/_cj() -- pulled out as a
 * pure, host-tested decision (see that header's comment) rather than kept as
 * a macro here. This _Static_assert pins uart_task_ids.h's THERMO_FAULT_*
 * bit names (used everywhere else in this driver and by
 * ui_page_thermo_faults.c) to the codec's literal values, so the two headers
 * can never silently drift apart -- see max31856_codec.h's
 * MAX31856_CODEC_FAULT_* comment. */
_Static_assert(THERMO_FAULT_OPEN == MAX31856_CODEC_FAULT_OPEN &&
               THERMO_FAULT_OVUV == MAX31856_CODEC_FAULT_OVUV &&
               THERMO_FAULT_TCRANGE == MAX31856_CODEC_FAULT_TCRANGE &&
               THERMO_FAULT_CJRANGE == MAX31856_CODEC_FAULT_CJRANGE,
               "MAX31856.h's THERMO_FAULT_* bit positions drifted from "
               "max31856_codec.h's MAX31856_CODEC_FAULT_* -- they must name "
               "the same SR register bits");

/* How long any caller will wait for another caller's register sequence. The
 * longest thing held under the channel mutex is a handful of bounded SPI
 * transfers through the owner task, so a wait past this means something is
 * wedged -- and a control loop blocked forever inside a thermocouple read is a
 * control loop that can no longer turn elements off. Report and return rather
 * than wait out a deadlock. */
#define MAX31856_LOCK_TIMEOUT_MS 2000u

static bool max31856_lock(MAX31856Class *ch)
{
    if (xSemaphoreTake(ch->lock, pdMS_TO_TICKS(MAX31856_LOCK_TIMEOUT_MS)) == pdTRUE) {
        return true;
    }
    ESP_LOGE(TAG, "ch%u: timed out after %ums waiting for the channel lock", ch->channel,
             (unsigned)MAX31856_LOCK_TIMEOUT_MS);
    return false;
}

static void max31856_unlock(MAX31856Class *ch)
{
    xSemaphoreGive(ch->lock);
}

/* "Usable right now", checked by every public entry point instead of trusting
 * `initialized` on its own. A struct a failed init left half-configured, or
 * one deinit has torn down, then returns ESP_ERR_INVALID_STATE instead of
 * dereferencing a stale device handle or a deleted mutex. */
static bool max31856_ready(const MAX31856Class *ch)
{
    return ch->initialized && ch->lock && ch->dev_attached && ch->bus && ch->bus->initialized;
}

/* --- Low-level register access ----------------------------------------
 * Every transfer goes through spi_owner_transfer_polling(), which owns the
 * queue, the ~CS bit-banging (each device's CS is a plain GPIO -- spics_io_num
 * is -1) and the actual spi_device_polling_transmit() call on its own task.
 * Nothing in this file touches the SPI driver directly except at init.
 *
 * DISPLAY_ST7796_PLAN.md 9.5: the _polling variant, not spi_owner_transfer(),
 * because every MAX31856 transfer here is <= MAX31856_MAX_XFER_LEN bytes
 * (well under the SPI FIFO) and measured IDF overhead on S3 is 11us for
 * spi_device_polling_transmit() versus 26us for the queued/ISR path -- for
 * transfers this short the queue/ISR round trip costs more than it saves.
 * This changes only which ESP-IDF call the shared owner task issues; the
 * data path, error semantics and return codes here are unchanged -- same
 * esp_err_t, same rx layout, same owner-task-is-sole-issuer invariant
 * (DISPLAY_ST7796_PLAN.md section 8). A polling transmit only ever runs on
 * the owner task's own thread (never from an ISR, never from this file's own
 * caller's task context), so its busy-wait cannot stall anything but that
 * one task for the duration of an 11us transfer. */

/* Burst read: one address byte with bit 7 clear, then `len` bytes clocked out
 * of SDO while zeros go in. The part auto-increments the address "as long as
 * CS remains low" (datasheet, Serial Interface), which is what lets
 * MAX31856_read() collect CJTH..SR in a single transaction instead of six. */
static esp_err_t max31856_read_burst(MAX31856Class *ch, uint8_t reg, uint8_t *out, size_t len)
{
    /* `out` is checked here as well as at the public entry points: this helper
     * is reached from several of them and a NULL landing in the memcpy below
     * would be a fault inside a transfer that had already happened. */
    if (!out || len == 0 || len > MAX31856_MAX_BURST_LEN) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t tx[MAX31856_MAX_XFER_LEN];
    uint8_t rx[MAX31856_MAX_XFER_LEN];
    memset(tx, 0, sizeof(tx));
    memset(rx, 0, sizeof(rx));
    tx[0] = (uint8_t)(reg & 0x7Fu); /* bit 7 = 0 selects a read */

    hal_status_t st = hal_spi_transfer_polling(&ch->dev, tx, len + 1u, rx, len + 1u, /*timeout_ms=*/0);
    esp_err_t err = max31856_hal_to_esp_err(st);
    if (err != ESP_OK) {
        return err;
    }

    /* rx[0] is whatever SDO held while the address was going out (high-Z, so
     * meaningless); the register data starts one byte later. */
    memcpy(out, &rx[1], len);
    return ESP_OK;
}

/* Burst write: address byte with bit 7 set (the 8Xh alias of the same
 * register), then the data bytes, same auto-increment. */
static esp_err_t max31856_write_burst(MAX31856Class *ch, uint8_t reg, const uint8_t *data,
                                      size_t len)
{
    if (!data || len == 0 || len > MAX31856_MAX_BURST_LEN) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t tx[MAX31856_MAX_XFER_LEN];
    tx[0] = MAX31856_WRITE_ADDR(reg);
    memcpy(&tx[1], data, len);

    hal_status_t st = hal_spi_transfer_polling(&ch->dev, tx, len + 1u, NULL, 0, /*timeout_ms=*/0);
    return max31856_hal_to_esp_err(st);
}

static esp_err_t max31856_write_u8(MAX31856Class *ch, uint8_t reg, uint8_t value)
{
    return max31856_write_burst(ch, reg, &value, 1);
}

/* --- Conversion-timing bookkeeping ------------------------------------- */

static uint8_t max31856_sample_count(uint8_t cr1)
{
    /* CR1.AVGSEL[2:0]: 000 = 1, 001 = 2, 010 = 4, 011 = 8, 1xx = 16. */
    uint8_t avgsel = (uint8_t)((cr1 >> 4) & 0x07u);
    return (avgsel >= 4u) ? 16u : (uint8_t)(1u << avgsel);
}

/* Unlocked core of MAX31856_conversion_time_ms(); the public wrapper takes the
 * mutex. */
static uint32_t max31856_conv_ms_raw(uint8_t cr0, uint8_t cr1, bool one_shot)
{
    bool filter_50hz = (cr0 & MAX31856_CR0_FILTER_50HZ) != 0;
    uint32_t samples = max31856_sample_count(cr1);
    uint32_t base;
    uint32_t adder;

    if (one_shot) {
        base = filter_50hz ? MAX31856_TCONV_ONESHOT_50HZ_MS : MAX31856_TCONV_ONESHOT_60HZ_MS;
        adder = filter_50hz ? MAX31856_AVG_ADDER_ONESHOT_50HZ_MS
                            : MAX31856_AVG_ADDER_ONESHOT_60HZ_MS;
    } else {
        base = filter_50hz ? MAX31856_TCONV_AUTO_50HZ_MS : MAX31856_TCONV_AUTO_60HZ_MS;
        adder = filter_50hz ? MAX31856_AVG_ADDER_AUTO_50HZ_MS : MAX31856_AVG_ADDER_AUTO_60HZ_MS;
    }

    return base + (samples - 1u) * adder;
}

static uint32_t max31856_conv_ms(const MAX31856Class *ch, bool one_shot)
{
    return max31856_conv_ms_raw(ch->cr0_shadow, ch->cr1_shadow, one_shot);
}

/* Marks "a conversion is on its way, and the earliest its result can exist is
 * now + t". Called whenever conversions are (re)started or a one-shot is
 * triggered; one_shot selects the longer timing, which is also correct for the
 * first conversion after CMODE goes high. Caller holds the mutex. */
static void max31856_arm_result(MAX31856Class *ch, bool one_shot)
{
    ch->next_result_due_tick = xTaskGetTickCount() + pdMS_TO_TICKS(max31856_conv_ms(ch, one_shot));
    ch->result_pending = true;
}

/* Marks "nothing is converting": normally-off mode with no one-shot in
 * flight, so no reading can ever be newer than the last one. */
static void max31856_disarm_result(MAX31856Class *ch)
{
    ch->result_pending = false;
}

/* Tick-wrap-safe "is the armed result due yet". The subtraction is done in the
 * unsigned tick type and reinterpreted as signed, so it stays correct across
 * the ~497-day wrap of a 32-bit tick counter at 100Hz. */
static bool max31856_result_due(const MAX31856Class *ch)
{
    if (!ch->result_pending) {
        return false;
    }
    TickType_t now = xTaskGetTickCount();
    return (int32_t)(now - ch->next_result_due_tick) >= 0;
}

/* Milliseconds since this channel last produced a usable conversion, for
 * MAX31856Reading::age_ms -- see MAX31856.h for why this exists alongside
 * `stale`. Same unsigned-subtract-then-reinterpret trick as
 * max31856_result_due() so it survives the tick counter wrapping; a negative
 * difference (only reachable if the tick counter went backwards) is reported
 * as 0 rather than as an enormous age. Caller holds the mutex. */
static uint32_t max31856_age_ms(const MAX31856Class *ch)
{
    if (!ch->has_good_result) {
        return MAX31856_READING_AGE_UNKNOWN;
    }
    int32_t elapsed = (int32_t)(xTaskGetTickCount() - ch->last_good_tick);
    if (elapsed < 0) {
        return 0;
    }
    uint64_t ms = (uint64_t)(uint32_t)elapsed * portTICK_PERIOD_MS;
    /* Only reachable after weeks without a single good conversion, at which
     * point the exact figure is meaningless and "unknown" is the honest
     * answer -- and it is already far past KILN_TEMP_STALE_AGE_MS either
     * way. */
    return (ms >= MAX31856_READING_AGE_UNKNOWN) ? MAX31856_READING_AGE_UNKNOWN : (uint32_t)ms;
}

/* --- Fault logging ----------------------------------------------------- */

/* Logs only when the interesting bits change, so a thermocouple that is
 * unplugged for an hour produces one WARN rather than one per auto-report
 * tick. Caller holds the channel mutex. */
static void max31856_log_faults(MAX31856Class *ch, uint8_t sr)
{
    uint8_t now = (uint8_t)(sr & MAX31856_LOGGED_FAULTS);
    uint8_t before = (uint8_t)(ch->logged_fault_status & MAX31856_LOGGED_FAULTS);
    if (now == before) {
        return;
    }
    ch->logged_fault_status = sr;

    if (now == 0u) {
        ESP_LOGI(TAG, "ch%u: hardware faults cleared (SR=0x%02X)", ch->channel, sr);
        return;
    }

    ESP_LOGW(TAG, "ch%u: SR=0x%02X%s%s%s%s", ch->channel, sr,
             (now & THERMO_FAULT_OPEN) ? " OPEN(thermocouple open circuit)" : "",
             (now & THERMO_FAULT_OVUV) ? " OVUV(input over/under voltage, conversions suspended)" : "",
             (now & THERMO_FAULT_TCRANGE) ? " TCRANGE(hot junction outside this type's range)" : "",
             (now & THERMO_FAULT_CJRANGE) ? " CJRANGE(cold junction outside -55..+125C)" : "");
}

/* --- Bus -------------------------------------------------------------- */

esp_err_t MAX31856_bus_init(MAX31856BusClass *bus,
                            spi_host_device_t host,
                            int sclk_gpio,
                            int mosi_gpio,
                            int miso_gpio)
{
    if (!bus) {
        return ESP_ERR_INVALID_ARG;
    }
    if (bus->initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    /* A caller is allowed to install the DRDY provider before the bus comes
     * up (the expander may well be started first), so carry those two fields
     * across the wipe instead of silently discarding them. */
    MAX31856_drdy_provider_t saved_provider = bus->drdy_provider;
    void *saved_ctx = bus->drdy_ctx;

    memset(bus, 0, sizeof(*bus));
    bus->host = host;
    bus->drdy_provider = saved_provider;
    bus->drdy_ctx = saved_ctx;

    /* HAL Phase 1b (2026-09-05): hal_spi_bus_init() folds together what used
     * to be two separate calls here (spi_bus_initialize() + spi_owner_init())
     * -- see firmware/hwAbstraction/esp/spi/hal_spi_esp.c, which does exactly
     * these two ESP-IDF/owner calls in order and carries forward the same
     * ALREADY_INIT ("someone else -- the ILI9488 driver -- already brought
     * this host up, reuse it") and queue/task-sizing behavior unchanged.
     * Queue depth 8: deep enough that all three channels plus a UART-driven
     * raw register poke can be in flight without a caller blocking on the
     * queue itself. dma_use_psram/async_flush: CONFIG_KILNCTL_SPI_DMA_USE_PSRAM
     * / CONFIG_KILNCTL_SPI_ASYNC_FLUSH, both default OFF. */
    hal_spi_bus_cfg_t cfg = {
        .sck_pin = sclk_gpio,
        .mosi_pin = mosi_gpio,
        .miso_pin = miso_gpio,
        .queue_len = 8,
        .task_priority = 5,
        .stack_depth = 4096,
        .core_id = HAL_CORE_ANY,
        .dma_use_psram = KILNCTL_SPI_DMA_USE_PSRAM ? true : false,
        .async_flush = KILNCTL_SPI_ASYNC_FLUSH ? true : false,
        /* Address byte + the longest burst. Nothing this driver sends is
         * bigger, and with DMA disabled the hardware FIFO caps a transfer at
         * 64 bytes anyway. NOTE for whoever brings up the ILI9488 on this same
         * bus: a framebuffer blit wants DMA and a much larger max_transfer_sz,
         * and only the first hal_spi_bus_init() on a host takes effect -- so
         * the display driver should initialize the bus with its own (larger)
         * config and let MAX31856_bus_init find it already up. */
        .max_transfer_sz = MAX31856_MAX_XFER_LEN,
        /* DMA disabled: every transfer here is <= 17 bytes, which fits the
         * FIFO, and it keeps the tx/rx buffers in this file ordinary stack
         * arrays with no DMA-capable-memory or alignment requirements. */
        .dma_chan = HAL_SPI_DMA_NONE,
    };
    hal_status_t st = hal_spi_bus_init(&bus->hal_bus, (int)host, &cfg);
    if (st != HAL_OK) {
        ESP_LOGE(TAG, "hal_spi_bus_init failed: %s", hal_status_to_name(st));
        return max31856_hal_to_esp_err(st);
    }

    bus->initialized = true;
    return ESP_OK;
}

esp_err_t MAX31856_bus_adopt(MAX31856BusClass *bus, spi_host_device_t host, hal_spi_bus_t *existing)
{
    if (!bus || !existing) {
        return ESP_ERR_INVALID_ARG;
    }
    if (bus->initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Same "carry the DRDY provider across the wipe" as MAX31856_bus_init()
     * above -- a caller is allowed to install it before the bus comes up. */
    MAX31856_drdy_provider_t saved_provider = bus->drdy_provider;
    void *saved_ctx = bus->drdy_ctx;

    memset(bus, 0, sizeof(*bus));
    bus->host = host;
    bus->drdy_provider = saved_provider;
    bus->drdy_ctx = saved_ctx;

    /* 2026-09-06: replaces the hal_spi_bus_init() call MAX31856_bus_init()
     * makes -- see that function's and hal_spi_bus_adopt()'s (interface/
     * hal_spi.h) doc comments for why. `existing` (main_boot_early.c's
     * shared bus, brought up with the display's larger config) is not
     * re-initialized here; bus->hal_bus just shares its owner. */
    hal_status_t st = hal_spi_bus_adopt(&bus->hal_bus, (int)host, existing);
    if (st != HAL_OK) {
        ESP_LOGE(TAG, "hal_spi_bus_adopt failed: %s", hal_status_to_name(st));
        return max31856_hal_to_esp_err(st);
    }

    bus->initialized = true;
    return ESP_OK;
}

esp_err_t MAX31856_bus_deinit(MAX31856BusClass *bus)
{
    if (!bus) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = ESP_OK;

    /* Channels first: each removes its own SPI device, and none of them may
     * outlive the owner task they post transfers to. */
    for (size_t i = 0; i < MAX31856_CHANNEL_COUNT; ++i) {
        if (bus->channels[i]) {
            esp_err_t e = MAX31856_deinit(bus->channels[i]);
            if (e != ESP_OK) {
                err = e;
            }
        }
    }

    /* HAL Phase 1b: hal_spi_bus_deinit() tears down the owner task/queue/pool
     * (spi_owner_deinit()) but deliberately never calls spi_bus_free() --
     * see interface/hal_spi.h's threading contract and
     * firmware/hwAbstraction/esp/spi/hal_spi_esp.c's own comment: a sibling
     * hal_spi_bus_t (the display's) may still be sharing this host, and this
     * backend has no way to see it. This is the same "only the original
     * owner frees it" rule this driver's bus_owned field used to implement
     * by hand; unreachable in practice today either way (nothing in this
     * firmware calls MAX31856_bus_deinit() -- see spi_owner_deinit()'s own
     * doc comment for the caller contract that would apply if that changes). */
    if (bus->initialized) {
        hal_status_t st = hal_spi_bus_deinit(&bus->hal_bus);
        if (st != HAL_OK) {
            err = max31856_hal_to_esp_err(st);
        }
    }

    bus->initialized = false;
    return err;
}

MAX31856Class *MAX31856_bus_channel(MAX31856BusClass *bus, uint8_t channel)
{
    if (!bus || channel >= MAX31856_CHANNEL_COUNT) {
        return NULL;
    }
    MAX31856Class *ch = bus->channels[channel];
    return (ch && ch->initialized) ? ch : NULL;
}

bool MAX31856_bus_spi_wedged(const MAX31856BusClass *bus)
{
    if (!bus || !bus->initialized) {
        return false;
    }
    return hal_spi_bus_is_wedged(&bus->hal_bus);
}

esp_err_t MAX31856_set_drdy_provider(MAX31856BusClass *bus,
                                     MAX31856_drdy_provider_t fn,
                                     void *ctx)
{
    if (!bus) {
        return ESP_ERR_INVALID_ARG;
    }
    /* Plain pointer stores of two words that are only ever read inside a
     * channel mutex; installing the provider is a start-up action, not
     * something a control loop does mid-flight. */
    bus->drdy_provider = fn;
    bus->drdy_ctx = ctx;
    return ESP_OK;
}

/* --- Channel bring-up -------------------------------------------------- */

esp_err_t MAX31856_init(MAX31856Class *ch,
                        MAX31856BusClass *bus,
                        uint8_t channel,
                        int cs_gpio,
                        int fault_gpio)
{
    if (!ch || !bus || channel >= MAX31856_CHANNEL_COUNT ||
        !GPIO_IS_VALID_OUTPUT_GPIO(cs_gpio) ||
        (fault_gpio >= 0 && !GPIO_IS_VALID_GPIO(fault_gpio))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!bus->initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Re-initializing a live channel would memset away the SPI device handle
     * and the mutex below without freeing either, and leave the bus registry
     * pointing at a struct whose contents just changed underneath it. Deinit
     * first, deliberately, or not at all. */
    if (ch->initialized || ch->dev_attached || ch->lock) {
        ESP_LOGE(TAG, "ch%u: init called on a channel that is already up", channel);
        return ESP_ERR_INVALID_STATE;
    }
    if (bus->channels[channel] && bus->channels[channel] != ch) {
        ESP_LOGE(TAG, "ch%u: another instance already owns this channel", channel);
        return ESP_ERR_INVALID_STATE;
    }

    memset(ch, 0, sizeof(*ch));
    ch->bus = bus;
    ch->channel = channel;
#if KILNCTL_SPI_HARDWARE_CS
    /* DISPLAY_ST7796_PLAN.md 9.4: the SPI peripheral (spics_io_num, set below
     * on dev_config) owns this pin. */
    ch->cs_gpio = -1;
#else
    /* HAL Phase 1b (2026-09-06): ch->cs_gpio is bookkeeping only now -- the
     * value that actually drives bit-banged CS is dev_cfg.cs_pin below,
     * captured by hal_spi_device_attach() at attach time and applied by the
     * adapter (hal_spi_esp.c) on every hal_spi_transfer_polling() call for
     * this device; hal_spi.h's transfer functions take no per-call cs_pin
     * argument, unlike the pre-HAL spi_owner_transfer_polling() call sites
     * this used to feed directly. Kept on the struct for logging/parity with
     * the KILNCTL_SPI_HARDWARE_CS branch, not read anywhere on the transfer
     * path any more. */
    ch->cs_gpio = cs_gpio;
#endif
    ch->fault_gpio = fault_gpio;

    esp_err_t err;
#if !KILNCTL_SPI_HARDWARE_CS
    /* ~CS is bit-banged by spi_owner around each transfer, so it has to idle
     * high from the moment it becomes an output -- a CS left low would let the
     * part latch whatever the display is clocking out. */
    gpio_config_t cs_conf = {
        .pin_bit_mask = (1ULL << (unsigned)cs_gpio),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&cs_conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ch%u: gpio_config(cs=%d) failed: %s", channel, cs_gpio,
                 esp_err_to_name(err));
        return err;
    }
    gpio_set_level((gpio_num_t)cs_gpio, 1);
#else
    /* DISPLAY_ST7796_PLAN.md 9.4: this pin is now driven by the SPI
     * peripheral via spics_io_num below -- configuring/driving it as a plain
     * GPIO here would fight the peripheral on the same wire. */
    err = ESP_OK;
#endif

    /* ~FAULT is an active-low output from the part with nothing pulling it up
     * on the daughterboard, so the internal pull-up is doing real work here.
     * No interrupt is attached: the level is sampled during MAX31856_read()
     * and reported in the reading, which is enough for a signal that only
     * changes at conversion rate and is always corroborated by SR. */
    if (fault_gpio >= 0) {
        gpio_config_t fault_conf = {
            .pin_bit_mask = (1ULL << (unsigned)fault_gpio),
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        err = gpio_config(&fault_conf);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "ch%u: gpio_config(fault=%d) failed: %s", channel, fault_gpio,
                     esp_err_to_name(err));
            return err;
        }
    }

    hal_spi_device_cfg_t dev_cfg = {
        .clock_hz = THERMO_SPI_CLOCK_HZ,
        .mode = HAL_SPI_MODE_1,
#if KILNCTL_SPI_HARDWARE_CS
        .hw_cs = cs_gpio,      /* DISPLAY_ST7796_PLAN.md 9.4: peripheral drives CS */
        .cs_pin = HAL_CS_NONE,
#else
        .hw_cs = HAL_CS_NONE,
        .cs_pin = cs_gpio, /* bit-banged CS: hal_spi.h's device_cfg.cs_pin is
                             * the pin THIS device is fixed to -- the adapter
                             * (hal_spi_esp.c) stores it at attach time and
                             * bit-bangs it on every hal_spi_transfer_polling()
                             * call for this device, matching what the pre-HAL
                             * spi_owner_transfer_polling() call sites did by
                             * passing ch->cs_gpio per call. (Fixed
                             * 2026-09-06, opus review: this used to be
                             * HAL_CS_NONE with a comment claiming CS was
                             * threaded through per-call, but hal_spi.h's
                             * transfer functions take no cs_pin argument --
                             * every read on this branch was clocking with CS
                             * idle-high, and a floating-SDO all-zero burst
                             * decodes as a plausible 0.0 C with no fault bit
                             * set.) */
#endif
        .queue_size = 1,
        .input_delay_ns = MAX31856_SPI_INPUT_DELAY_NS,
    };
    hal_status_t attach_st = hal_spi_device_attach(&bus->hal_bus, &ch->dev, &dev_cfg);
    if (attach_st != HAL_OK) {
        ESP_LOGE(TAG, "ch%u: hal_spi_device_attach failed: %s", channel, hal_status_to_name(attach_st));
        return max31856_hal_to_esp_err(attach_st);
    }
    ch->dev_attached = true;

    ch->lock = xSemaphoreCreateMutex();
    if (!ch->lock) {
        ESP_LOGE(TAG, "ch%u: failed to allocate mutex", channel);
        /* HAL Phase 1b // INTERFACE MISMATCH: hal_spi.h has no
         * hal_spi_device_detach()/hal_spi_bus's device-removal counterpart
         * to hal_spi_device_attach() -- the pre-HAL code called
         * spi_bus_remove_device(ch->dev) here. This leaves the ESP-IDF SPI
         * device slot attached (a bounded, one-time leak of a device handle
         * on a rare allocation-failure path at boot, not a functional or
         * safety issue -- ch->dev is about to be zeroed and this channel
         * never used again) rather than adding a device-lifecycle entry
         * point to the portable interface for a single failure path. Flagged
         * here rather than silently dropped; add hal_spi_device_detach() if
         * a real teardown need shows up. */
        memset(&ch->dev, 0, sizeof(ch->dev));
        ch->dev_attached = false;
        return ESP_ERR_NO_MEM;
    }

    /* Seed the shadows with the part's documented power-on defaults (Table 6:
     * CR0 = 00h, CR1 = 03h -> type K, 1 sample, MASK = FFh -> every fault
     * masked off the ~FAULT pin). No register is written here: the caller may
     * want a different configuration anyway, and MAX31856_configure() rewrites
     * both control registers unconditionally. */
    ch->cr0_shadow = 0x00u;
    ch->cr1_shadow = 0x03u;
    ch->mask_shadow = 0xFFu;
    max31856_disarm_result(ch); /* CMODE = 0 out of reset: nothing is converting */
    ch->logged_fault_status = 0u;
    ch->live_armed = false;
    ch->live_suspect = false;
    ch->live_next_due_ms = 0u;
    ch->initialized = true;
    bus->channels[channel] = ch;
    return ESP_OK;
}

esp_err_t MAX31856_deinit(MAX31856Class *ch)
{
    if (!ch) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = ESP_OK;

    /* Take the lock before tearing anything down, so a transfer that is
     * already in flight finishes first: freeing the SPI device or deleting the
     * mutex out from under MAX31856_read() would fault in another task. The
     * `initialized` flag is cleared while still holding it, which is what stops
     * a caller that passed max31856_ready() a moment ago from proceeding. */
    bool locked = ch->lock && max31856_lock(ch);
    ch->initialized = false;

    /* Leave the part not converting rather than free-running into a dead
     * driver -- best effort; a part that is already unreachable stays that
     * way and the error is ignored on the way out. */
    if (ch->dev_attached && ch->bus && ch->bus->initialized) {
        (void)max31856_write_u8(ch, MAX31856_REG_CR0,
                                (uint8_t)(ch->cr0_shadow & ~MAX31856_CR0_CMODE));
    }

    if (ch->bus && ch->channel < MAX31856_CHANNEL_COUNT &&
        ch->bus->channels[ch->channel] == ch) {
        ch->bus->channels[ch->channel] = NULL;
    }

    /* HAL Phase 1b // INTERFACE MISMATCH: hal_spi.h has no
     * hal_spi_device_detach() counterpart to hal_spi_device_attach() -- the
     * pre-HAL code called spi_bus_remove_device(ch->dev) here. Same
     * bounded-leak reasoning as MAX31856_init()'s allocation-failure comment
     * above: this path frees this driver's own bookkeeping (ch->dev_attached
     * goes false, the channel is fully usable again from this driver's point
     * of view) but leaves the ESP-IDF SPI device slot attached underneath.
     * MAX31856_deinit() is only called from the boot-time init/configure
     * failure paths (never at runtime: it races lock waiters, ZR-17), so this
     * is not a live runtime leak -- flagged rather than silently dropped; add
     * hal_spi_device_detach() to interface/hal_spi.h (and every backend) if a
     * real repeated attach/detach cycle is ever needed. */
    if (ch->dev_attached) {
        ch->dev_attached = false;
        memset(&ch->dev, 0, sizeof(ch->dev));
    }

    /* Device handle gone first, mutex last: nothing can start a new transfer
     * once dev is NULL, so this is the point at which the lock has no more
     * work to protect. */
    if (ch->lock) {
        SemaphoreHandle_t lock = ch->lock;
        ch->lock = NULL;
        if (locked) {
            xSemaphoreGive(lock);
        }
        vSemaphoreDelete(lock);
    }

    return err;
}

void MAX31856_config_default(MAX31856Config *cfg)
{
    if (!cfg) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg->tc_type = THERMO_TC_K;  /* what this kiln ships with */
    cfg->avg_mode = THERMO_AVG_1;
    cfg->filter_50hz = false;    /* 60Hz mains */
    cfg->oc_detect = MAX31856_OC_MODE1; /* kiln thermocouple loops are well under 5k */
    cfg->cj_sensor_disabled = false;
    cfg->interrupt_fault_mode = false; /* comparator mode: fault bits self-clear */
#ifdef CONFIG_KILNCTL_THERMO_DEFAULT_AUTO_CONVERT
    cfg->auto_convert = true;
#else
    cfg->auto_convert = false;
#endif
}

esp_err_t MAX31856_start_all(MAX31856BusClass *bus, MAX31856Class *channels,
                             hal_spi_bus_t *shared_bus)
{
    if (!bus || !channels || !shared_bus) {
        return ESP_ERR_INVALID_ARG;
    }

    /* 2026-09-06: adopts main_boot_early.c's already-live shared bus instead
     * of calling MAX31856_bus_init() (which used to call hal_spi_bus_init()
     * itself and hit that function's now-removed ALREADY_INIT recovery,
     * since main_boot_early.c always brings the shared host up first with
     * the display's larger config) -- see MAX31856_bus_adopt()'s doc
     * comment. */
    esp_err_t err = MAX31856_bus_adopt(bus, KILN_SPI_HOST, shared_bus);
    if (err != ESP_OK) {
        return err;
    }

    /* Rotated one position vs the CS0/CS1/CS2 order HARDWARE.md's J6/J5 pin
     * table describes: on the physically populated thermocouple daughterboard,
     * the screw terminal silkscreened "N" is actually wired to the MAX31856
     * that CS(N-1 mod 3) drives, not CS(N). Confirmed on the bench by
     * unplugging each terminal in turn and noting which logical channel
     * faulted (terminal 2 -> ch1 faulted, terminal 1 -> ch0, terminal 0 ->
     * ch2 -- a fixed rotation, not a random miswire). Rotating this array so
     * logical channel index i reads the chip actually fed by terminal i
     * fixes it at the one place every downstream consumer (zone thermo_mask
     * bits, the dashboard's "Channel N", LCD, MCP tools) reads from --
     * nothing downstream needs its own compensating remap. */
    static const int cs_pins[MAX31856_CHANNEL_COUNT] = {
        THERMO_CS2_IO, THERMO_CS0_IO, THERMO_CS1_IO,
    };
    static const int fault_pins[MAX31856_CHANNEL_COUNT] = {
        THERMO_FAULT2_IO, THERMO_FAULT0_IO, THERMO_FAULT1_IO,
    };

    MAX31856Config cfg;
    MAX31856_config_default(&cfg);

    esp_err_t last_err = ESP_OK;
    for (uint8_t i = 0; i < MAX31856_CHANNEL_COUNT; ++i) {
        MAX31856Class *ch = &channels[i];

        esp_err_t e = MAX31856_init(ch, bus, i, cs_pins[i], fault_pins[i]);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "ch%u: init failed: %s", i, esp_err_to_name(e));
            last_err = e;
            continue;
        }

        e = MAX31856_configure(ch, &cfg);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "ch%u: configure failed: %s", i, esp_err_to_name(e));
            MAX31856_deinit(ch);
            last_err = e;
            continue;
        }

        /* Let open-circuit and over/undervoltage reach the ~FAULT pin; the
         * part masks everything by default (MASK = FFh), which would leave the
         * three ~FAULT GPIOs permanently idle. */
        e = MAX31856_set_fault_mask(ch, MAX31856_DEFAULT_FAULT_MASK);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "ch%u: fault mask write failed: %s", i, esp_err_to_name(e));
            MAX31856_deinit(ch);
            last_err = e;
            continue;
        }

        /* Presence check. A missing part (unpopulated channel, unplugged
         * daughterboard) leaves MISO floating or pulled, so CR1 reads back as
         * 00h or FFh -- neither of which is the 03h (type K, 1 sample) that
         * MAX31856_config_default just wrote. Verifying a register we wrote
         * ourselves also catches a bus that clocks but garbles, which a bare
         * "did the transfer return ESP_OK" check would not: spi_owner_transfer
         * succeeds happily against an empty socket. */
        uint8_t cr1 = 0;
        e = MAX31856_read_reg(ch, MAX31856_REG_CR1, &cr1, 1);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "ch%u: CR1 read-back failed: %s", i, esp_err_to_name(e));
            MAX31856_deinit(ch);
            last_err = e;
            continue;
        }
        if (cr1 != ch->cr1_shadow) {
            ESP_LOGE(TAG, "ch%u: CR1 read back 0x%02X, expected 0x%02X -- part not responding on CS%d",
                     i, cr1, ch->cr1_shadow, cs_pins[i]);
            MAX31856_deinit(ch);
            last_err = ESP_ERR_INVALID_RESPONSE;
            continue;
        }

        ESP_LOGI(TAG, "ch%u ready: CS=%d ~FAULT=%d CR0=0x%02X CR1=0x%02X (%s, %u sample(s), %s)",
                 i, cs_pins[i], fault_pins[i], ch->cr0_shadow, ch->cr1_shadow,
                 (ch->cr0_shadow & MAX31856_CR0_CMODE) ? "auto" : "one-shot",
                 (unsigned)max31856_sample_count(ch->cr1_shadow),
                 (ch->cr0_shadow & MAX31856_CR0_FILTER_50HZ) ? "50Hz" : "60Hz");
    }

    return last_err;
}

/* --- Configuration ----------------------------------------------------- */

/* ZR-23: ~DRDY is released only by reading the temperature registers, not by
 * writing CR0. After the part is stopped (or repaired) a conversion that
 * completed under the OLD configuration would still look fresh; this dummy
 * burst (the same CJTH..SR read MAX31856_read uses) discards it. Lock held. */
static esp_err_t max31856_discard_pending_result(MAX31856Class *ch)
{
    uint8_t buf[6];
    return max31856_read_burst(ch, MAX31856_REG_CJTH, buf, sizeof(buf));
}

#define MAX31856_REPAIR_FAST_TRIES 3u /* ZR-32 */
#define MAX31856_REPAIR_COUNT_MAX 14u /* ZR-40: bounded cycle 3..14, one log per 12 passes */

/* ZR-40: backoff is derived from the failure count (no separate flag). */
static bool max31856_repair_backoff(const MAX31856Class *ch)
{
    return ch->repair_fail_count >= MAX31856_REPAIR_FAST_TRIES;
}

/* ZR-30/36: the dummy read does not stop a conversion still in flight under the
 * old configuration (the datasheet does not say a CR0 write aborts one). Any
 * DRDY before now + the longest one-shot conversion time of the part's old
 * config (shadows, or the live config at repair) and the new one is stale.
 * `other_*` is the second config (intended at configure, live at repair). Lock held. */
static void max31856_start_discard(MAX31856Class *ch, uint8_t other_cr0, uint8_t other_cr1)
{
    uint32_t a = max31856_conv_ms(ch, true);
    uint32_t b = max31856_conv_ms_raw(other_cr0, other_cr1, true);
    uint32_t ms = a > b ? a : b;
    /* ZR-43: round the conversion time up to whole ticks and add one: the current
     * tick is partly gone, so plain truncation can be a full tick short. */
    uint32_t ticks = max31856_discard_ticks(ms, (uint32_t)portTICK_PERIOD_MS);
    TickType_t until = xTaskGetTickCount() + (TickType_t)ticks;
    /* ZR-42: an open window is never shortened by a later, shorter one. */
    if (!ch->discard_active || (int32_t)(until - ch->discard_until_tick) > 0) {
        ch->discard_until_tick = until;
    }
    ch->discard_active = true;
}

/* True strictly before the deadline. Lock held. */
static bool max31856_discard_before_deadline(const MAX31856Class *ch)
{
    return ch->discard_active && (int32_t)(xTaskGetTickCount() - ch->discard_until_tick) < 0;
}

/* ZR-36: a read inside the window, and the FIRST read at/after the deadline, are
 * stale (a stale ~DRDY stays asserted until read, so time alone cannot expire
 * it). That read releases DRDY and closes the window. Lock held. */
static bool max31856_discard_consume_read(MAX31856Class *ch)
{
    if (!ch->discard_active) {
        return false;
    }
    if ((int32_t)(xTaskGetTickCount() - ch->discard_until_tick) >= 0) {
        ch->discard_active = false;
    }
    return true;
}

esp_err_t MAX31856_configure(MAX31856Class *ch, const MAX31856Config *cfg)
{
    if (!ch || !cfg) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!max31856_ready(ch)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (cfg->tc_type > 0x0Fu || cfg->avg_mode > 0x07u || cfg->oc_detect > 0x03u) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t cr1 = (uint8_t)(((cfg->avg_mode & 0x07u) << 4) | (cfg->tc_type & 0x0Fu));

    /* CR0 with CMODE deliberately left out; it goes back in at the end. */
    uint8_t cr0_stopped = (uint8_t)((cfg->oc_detect & 0x03u) << 4);
    if (cfg->filter_50hz) {
        cr0_stopped |= MAX31856_CR0_FILTER_50HZ;
    }
    if (cfg->cj_sensor_disabled) {
        cr0_stopped |= MAX31856_CR0_CJ_DISABLE;
    }
    if (cfg->interrupt_fault_mode) {
        cr0_stopped |= MAX31856_CR0_FAULT_INT;
    }

    if (!max31856_lock(ch)) {
        return ESP_ERR_TIMEOUT;
    }

    /* Step 1: conversions off, with the new 50/60Hz bit already in place.
     * The datasheet is explicit about this one: "Change the notch frequency
     * only while in the 'Normally Off' mode - not in the Automatic Conversion
     * mode." Writing CR0 with CMODE = 0 satisfies that whether or not the
     * filter bit actually changed, which is cheaper to reason about than
     * comparing against the shadow and conditionally stopping. */
    esp_err_t err = max31856_write_u8(ch, MAX31856_REG_CR0, cr0_stopped);
    if (err != ESP_OK) {
        /* Step 1 failed: nothing was changed as far as the driver knows, so
         * shadows and the good-result history stay as they were. */
        ESP_LOGE(TAG, "ch%u: configure step 1 failed: %s", ch->channel, esp_err_to_name(err));
        max31856_unlock(ch);
        return err;
    }
    max31856_start_discard(ch, cr0_stopped, cr1); /* ZR-30/36: OLD shadows vs the new config */
    ch->cr0_shadow = cr0_stopped;
    max31856_disarm_result(ch); /* nothing is converting right now */
    /* ZR-20: a conversion linearised for the old tc_type must not stay ok
     * with a real age once the part is stopped for reconfiguration. */
    ch->has_good_result = false;

    const uint8_t cr0_running = (uint8_t)(cr0_stopped | MAX31856_CR0_CMODE);
    const uint8_t cr0_intended = cfg->auto_convert ? cr0_running : cr0_stopped;

    /* ZR-23: release ~DRDY so a conversion made with the old tc_type is not
     * reported fresh. A failed dummy read is handled like a failed write. */
    err = max31856_discard_pending_result(ch);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ch%u: configure DRDY release read failed: %s; live_check will repair",
                 ch->channel, esp_err_to_name(err));
        goto intended_unconfirmed;
    }

    /* Step 2: CR1 while still stopped -- "The Thermocouple Voltage
     * Conversion Averaging Mode settings should not be changed while
     * conversions are taking place." */
    err = max31856_write_u8(ch, MAX31856_REG_CR1, cr1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ch%u: configure step 2 (CR1) failed: %s; live_check will repair",
                 ch->channel, esp_err_to_name(err));
intended_unconfirmed:
        /* ZR-17/18/19: no runtime deinit (it races lock waiters). Record the
         * INTENDED state in the shadows, so MAX31856_live_check sees the part
         * differ (CR1 unconfirmed, CMODE still off) and rewrites it. Until
         * then has_good_result is false: age UNKNOWN is not ok. */
        ch->cr1_shadow = cr1;
        ch->cr0_shadow = cr0_intended;
        ch->cfg_unconfirmed = true; /* ZR-24 */
        ch->repair_fail_count = 0u;
        max31856_unlock(ch);
        return err;
    }
    ch->cr1_shadow = cr1;

    /* Step 3: restore the requested conversion mode. */
    if (cfg->auto_convert) {
        err = max31856_write_u8(ch, MAX31856_REG_CR0, cr0_running);
        /* Intended running value in the shadow either way: on failure the part
         * still has CMODE off, so live_check mismatches and repairs it. */
        ch->cr0_shadow = cr0_running;
        if (err == ESP_OK) {
            /* The first conversion after CMODE goes high takes the longer
             * 1-shot time, not the steady-state automatic one. */
            max31856_arm_result(ch, true);
        } else {
            ch->cfg_unconfirmed = true; /* ZR-24 */
            ch->repair_fail_count = 0u;
            ESP_LOGE(TAG, "ch%u: configure step 3 (CR0 run) failed: %s; live_check will repair",
                     ch->channel, esp_err_to_name(err));
        }
    }
    if (err == ESP_OK) {
        ch->cfg_unconfirmed = false;
        ch->repair_fail_count = 0u;
    }

    max31856_unlock(ch);
    return err;
}

esp_err_t MAX31856_config_channel(MAX31856Class *ch,
                                  uint8_t tc_type,
                                  uint8_t avg_mode,
                                  bool filter_50hz,
                                  bool auto_convert)
{
    /* Range-checked here as well as in MAX31856_configure, so the wire's
     * CONFIG_CHANNEL cannot silently have its type or averaging code truncated
     * into a different, valid-looking setting. */
    if (tc_type > 0x0Fu || avg_mode > 0x07u) {
        return ESP_ERR_INVALID_ARG;
    }
    MAX31856Config cfg;
    MAX31856_config_default(&cfg);
    cfg.tc_type = tc_type;
    cfg.avg_mode = avg_mode;
    cfg.filter_50hz = filter_50hz;
    cfg.auto_convert = auto_convert;
    return MAX31856_configure(ch, &cfg);
}

esp_err_t MAX31856_get_config(MAX31856Class *ch, MAX31856Config *out_cfg)
{
    if (!ch || !out_cfg) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!max31856_ready(ch)) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!max31856_lock(ch)) {
        return ESP_ERR_TIMEOUT;
    }
    uint8_t cr0 = ch->cr0_shadow;
    uint8_t cr1 = ch->cr1_shadow;
    max31856_unlock(ch);

    memset(out_cfg, 0, sizeof(*out_cfg));
    out_cfg->tc_type = (uint8_t)(cr1 & 0x0Fu);
    out_cfg->avg_mode = (uint8_t)((cr1 >> 4) & 0x07u);
    out_cfg->filter_50hz = (cr0 & MAX31856_CR0_FILTER_50HZ) != 0;
    out_cfg->auto_convert = (cr0 & MAX31856_CR0_CMODE) != 0;
    out_cfg->oc_detect = (uint8_t)((cr0 >> 4) & 0x03u);
    out_cfg->cj_sensor_disabled = (cr0 & MAX31856_CR0_CJ_DISABLE) != 0;
    out_cfg->interrupt_fault_mode = (cr0 & MAX31856_CR0_FAULT_INT) != 0;
    return ESP_OK;
}

esp_err_t MAX31856_set_conversion_mode(MAX31856Class *ch, bool automatic)
{
    if (!ch) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!max31856_ready(ch)) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!max31856_lock(ch)) {
        return ESP_ERR_TIMEOUT;
    }

    uint8_t cr0 = ch->cr0_shadow;
    if (automatic) {
        cr0 |= MAX31856_CR0_CMODE;
    } else {
        cr0 = (uint8_t)(cr0 & ~MAX31856_CR0_CMODE);
    }

    esp_err_t err = max31856_write_u8(ch, MAX31856_REG_CR0, cr0);
    if (err == ESP_OK) {
        ch->cr0_shadow = cr0;
        if (automatic) {
            max31856_arm_result(ch, true); /* first auto conversion = 1-shot timing */
        } else {
            max31856_disarm_result(ch);
        }
    }

    max31856_unlock(ch);
    return err;
}

esp_err_t MAX31856_set_thresholds(MAX31856Class *ch,
                                  float tc_high_c,
                                  float tc_low_c,
                                  int8_t cj_high_c,
                                  int8_t cj_low_c)
{
    if (!ch) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!max31856_ready(ch)) {
        return ESP_ERR_INVALID_STATE;
    }
    /* A NaN threshold would encode as 0 degC -- a threshold in the middle of
     * the working range, silently. Reject it instead: the caller asked for
     * something the register cannot express. */
    if (isnan(tc_high_c) || isnan(tc_low_c)) {
        return ESP_ERR_INVALID_ARG;
    }

    int16_t tc_high = max31856_encode_tc_threshold(tc_high_c);
    int16_t tc_low = max31856_encode_tc_threshold(tc_low_c);

    /* CJHF/CJLF are plain 8-bit two's complement at 1 degC per LSB (sign +
     * 2^6..2^0), so the wire's int8 degC needs no scaling at all. They are
     * adjacent, so one burst write covers both. */
    uint8_t cj_bytes[2] = { (uint8_t)cj_high_c, (uint8_t)cj_low_c };
    /* LTHFTH:LTHFTL and LTLFTH:LTLFTL are likewise adjacent pairs, MSB first
     * ("Data is read from or written to the registers MSB first"). */
    uint8_t tc_high_bytes[2] = { (uint8_t)((uint16_t)tc_high >> 8), (uint8_t)(tc_high & 0xFF) };
    uint8_t tc_low_bytes[2] = { (uint8_t)((uint16_t)tc_low >> 8), (uint8_t)(tc_low & 0xFF) };

    if (!max31856_lock(ch)) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = max31856_write_burst(ch, MAX31856_REG_CJHF, cj_bytes, sizeof(cj_bytes));
    if (err == ESP_OK) {
        err = max31856_write_burst(ch, MAX31856_REG_LTHFTH, tc_high_bytes, sizeof(tc_high_bytes));
    }
    if (err == ESP_OK) {
        err = max31856_write_burst(ch, MAX31856_REG_LTLFTH, tc_low_bytes, sizeof(tc_low_bytes));
    }
    max31856_unlock(ch);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ch%u: threshold write failed: %s", ch->channel, esp_err_to_name(err));
    }
    return err;
}

esp_err_t MAX31856_set_cj_offset(MAX31856Class *ch, float offset_c)
{
    if (!ch || isnan(offset_c)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!max31856_ready(ch)) {
        return ESP_ERR_INVALID_STATE;
    }

    /* CJTO is sign + 2^2..2^-4: 1/16 degC per LSB over -8.0 .. +7.9375 degC.
     * Anything further out simply has no encoding, so clamp loudly rather than
     * wrapping the two's-complement value into a plausible-looking offset of
     * the wrong sign. */
    float clamped = offset_c;
    if (clamped > MAX31856_CJ_OFFSET_MAX_C) {
        clamped = MAX31856_CJ_OFFSET_MAX_C;
    } else if (clamped < MAX31856_CJ_OFFSET_MIN_C) {
        clamped = MAX31856_CJ_OFFSET_MIN_C;
    }
    if (clamped != offset_c) {
        ESP_LOGW(TAG, "ch%u: CJ offset %.4f degC out of range, clamped to %.4f", ch->channel,
                 (double)offset_c, (double)clamped);
    }

    int8_t raw = (int8_t)roundf(clamped / MAX31856_CJ_OFFSET_C_PER_LSB);

    if (!max31856_lock(ch)) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = max31856_write_u8(ch, MAX31856_REG_CJTO, (uint8_t)raw);
    max31856_unlock(ch);
    return err;
}

esp_err_t MAX31856_set_fault_mask(MAX31856Class *ch, uint8_t mask)
{
    if (!ch) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!max31856_ready(ch)) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Bits 7:6 are reserved; write them as the factory default 1s do rather
     * than inventing values for read-only bits. */
    uint8_t value = (uint8_t)((mask & MAX31856_MASK_ALL) | 0xC0u);

    if (!max31856_lock(ch)) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = max31856_write_u8(ch, MAX31856_REG_MASK, value);
    if (err == ESP_OK) {
        ch->mask_shadow = value;
    }
    max31856_unlock(ch);
    return err;
}

/* --- Measurement ------------------------------------------------------- */

esp_err_t MAX31856_trigger_one_shot(MAX31856Class *ch)
{
    if (!ch) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!max31856_ready(ch)) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!max31856_lock(ch)) {
        return ESP_ERR_TIMEOUT;
    }

    /* ZR-24: the part may still hold the old CR1 (tc_type); a conversion now
     * would carry a real age under the wrong type. live_check repairs first. */
    /* ZR-30: also refused while a stale conversion may still complete (its
     * DRDY would be indistinguishable from this one's and gets discarded). */
    if (ch->cfg_unconfirmed) {
        max31856_unlock(ch);
        return ESP_ERR_INVALID_STATE;
    }
    /* ZR-39: inside the window is a retry-soon condition, distinct from not ready. */
    if (max31856_discard_before_deadline(ch)) {
        max31856_unlock(ch);
        return ESP_ERR_NOT_FINISHED;
    }
    /* ZR-36: release any pending (old-config) result before the new conversion,
     * so a stale ~DRDY cannot pass for this one. Also closes an expired window. */
    esp_err_t derr = max31856_discard_pending_result(ch);
    if (derr != ESP_OK) {
        max31856_unlock(ch);
        return derr;
    }
    ch->discard_active = false;

    /* 1SHOT self-clears in hardware ("This bit self clears to 0"), so it is
     * written on top of the shadow but never stored in it -- otherwise every
     * later CR0 write would re-trigger a conversion. The conversion actually
     * starts when ~CS rises at the end of this transaction, which spi_owner
     * does for us. */
    esp_err_t err = max31856_write_u8(ch, MAX31856_REG_CR0,
                                      (uint8_t)(ch->cr0_shadow | MAX31856_CR0_ONESHOT));
    if (err == ESP_OK) {
        max31856_arm_result(ch, true);
    }

    max31856_unlock(ch);
    return err;
}

esp_err_t MAX31856_read(MAX31856Class *ch, MAX31856Reading *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Fill in the failure answer first, so every early return below is already
     * honest: NaN temperatures, no fault bits, spi_failed set. */
    memset(out, 0, sizeof(*out));
    out->tc_temperature_c = NAN;
    out->cj_temperature_c = NAN;
    out->spi_failed = true;
    out->stale = true;
    out->age_ms = MAX31856_READING_AGE_UNKNOWN;

    if (!ch) {
        return ESP_ERR_INVALID_ARG;
    }
    /* j7ride review L1: every answer, including the failure ones, carries the true conversion counter, so a failed
     * read is never mistaken for a counter that fell back to 0 (the Pico would see N, 0, N as two advances). A plain
     * u8 read; the writer only increments it under the channel lock. */
    out->conv_count = ch->conv_count;
    if (!max31856_ready(ch)) {
        return ESP_ERR_INVALID_STATE;
    }
    out->channel = ch->channel;

    /* A finite wait: a caller that cannot get the lock gets the failure answer
     * already staged above (NaN, spi_failed) rather than blocking forever
     * behind whatever is wedged. */
    if (!max31856_lock(ch)) {
        return ESP_ERR_TIMEOUT;
    }

    out->fault_pin_asserted = (ch->fault_gpio >= 0) &&
                              (gpio_get_level((gpio_num_t)ch->fault_gpio) == 0);

    /* Sample ~DRDY *before* the burst: reading CJTH/CJTL (or the LTCB
     * registers) is exactly what releases ~DRDY back high, so asking
     * afterwards would always report "no new data". */
    bool drdy_known = false;
    bool drdy_asserted = false;
    if (ch->bus->drdy_provider) {
        drdy_known = ch->bus->drdy_provider(ch->channel, &drdy_asserted, ch->bus->drdy_ctx);
    }

    /* One transaction, six registers: CJTH, CJTL, LTCBH, LTCBM, LTCBL, SR.
     * Doing this as separate single-byte reads would not only cost six
     * transactions, it would let a conversion land between them and hand back
     * a cold-junction value from one conversion and a hot-junction value from
     * the next. */
    uint8_t buf[6];
    esp_err_t err = max31856_read_burst(ch, MAX31856_REG_CJTH, buf, sizeof(buf));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ch%u: temperature burst read failed: %s", ch->channel,
                 esp_err_to_name(err));
        /* The temperatures stay NaN (staged above) -- but how long it has
         * been since this channel last had a good one is still known, and is
         * exactly what a UI needs to decide between "one bad poll" and "this
         * sensor has been gone for a while". */
        out->age_ms = max31856_age_ms(ch);
        max31856_unlock(ch);
        return err;
    }

    out->cj_temperature_c = max31856_decode_cj(buf[0], buf[1]);
    out->tc_temperature_c = max31856_decode_tc(buf[2], buf[3], buf[4]);
    out->fault_status = buf[5];
    out->spi_failed = false;
    out->continuous = (ch->cr0_shadow & MAX31856_CR0_CMODE) != 0;

    /* The transfer succeeded, which says nothing about whether the number it
     * carried means anything. An open thermocouple, an over/undervoltage input
     * (conversions suspended, so LTCB still holds the pre-fault value), a hot
     * junction outside the type's linearization range, OR an out-of-range
     * cold junction (LTCB is cold-junction-COMPENSATED in hardware, so a bad
     * CJ reading taints the hot-junction number too -- see
     * max31856_fault_invalidates_tc()'s 2026-08-27 doc comment) all leave a
     * perfectly plausible-looking but meaningless temperature in the
     * register. Report NaN for those: the fault bits say why, and no caller
     * can mistake a NaN for a cold kiln, nor a plausible-but-wrong number for
     * a real one. */
    if (max31856_fault_invalidates_tc(out->fault_status)) {
        out->tc_temperature_c = NAN;
    }
    if (max31856_fault_invalidates_cj(out->fault_status)) {
        out->cj_temperature_c = NAN;
    }
    /* A decode that produced a non-finite float has no business being reported
     * as a temperature either -- belt and braces around the fixed-point maths
     * above, which cannot currently produce one. */
    if (!isfinite(out->tc_temperature_c) && !isnan(out->tc_temperature_c)) {
        out->tc_temperature_c = NAN;
    }

    /* Freshness. With a DRDY provider this is the hardware's own answer; the
     * fallback can only say "not enough time has passed for a new conversion
     * to exist", which catches polling faster than the part converts but not a
     * part that has stopped converting altogether. That limitation is why the
     * provider hook exists -- see MAX31856_drdy_provider_t. */
    bool fresh = drdy_known ? drdy_asserted : max31856_result_due(ch);
    /* ZR-30: the registers were just read (DRDY released); a conversion that
     * completes inside the discard window belongs to the old configuration. */
    if (max31856_discard_consume_read(ch)) {
        fresh = false;
    }
    out->stale = !fresh;

    if (fresh) {
        if (ch->cr0_shadow & MAX31856_CR0_CMODE) {
            /* Still free-running: the next result is one steady-state
             * conversion away (the shorter of the two timings -- the pipeline
             * is already primed). */
            ch->next_result_due_tick =
                xTaskGetTickCount() + pdMS_TO_TICKS(max31856_conv_ms(ch, false));
            ch->result_pending = true;
        } else {
            max31856_disarm_result(ch); /* nothing more coming until asked */
        }
    }

    /* Age bookkeeping. A conversion only counts as "good" if it is new AND
     * carried a usable number: an open thermocouple keeps answering forever,
     * and letting that refresh the age would hide a dead sensor behind a
     * permanently young reading. */
    if (fresh && !isnan(out->tc_temperature_c) && !ch->cfg_unconfirmed) {
        ch->last_good_tick = xTaskGetTickCount();
        ch->has_good_result = true;
        /* j7ride: a TRUE conversion is only proven by the hardware ~DRDY line; the timing fallback never counts. */
        if (drdy_known && drdy_asserted) {
            ch->conv_count++;
        }
    }
    out->conv_count = ch->conv_count;
    out->age_ms = max31856_age_ms(ch);

    max31856_log_faults(ch, out->fault_status);

    max31856_unlock(ch);
    return ESP_OK;
}

/* HW_ABSTRACTION.md "Still open": thermocouple read-cycle latency, made
 * reportable the same way lvgl_port.c's flush stats are -- measured here
 * because MAX31856_read_all() is the one place every caller (thermo_owner's
 * CMD_READ_ALL, profile_executor.c, dashboard_http.c, autotune_engine.c)
 * converges on for "read every channel", so instrumenting it once covers all
 * of them rather than duplicating a timer at each call site. Spans exactly
 * the loop of per-channel MAX31856_read() SPI transactions below (the actual
 * conversion-register burst reads), not any conversion-wait/backoff sleeping
 * -- MAX31856_read() itself does not block on conversion time (see its own
 * `stale` comment above), so this is already "the read, not the wait".
 * Single-writer stats (bus->lock only guards per-channel register access, not
 * this whole-bus loop), same volatile-plain-read/write convention as
 * lvgl_port.c's s_last_flush_us/s_max_flush_us -- worst case one caller reads
 * a value mid-update from a concurrent MAX31856_read_all() on another task,
 * which is the same staleness every other pull-based diagnostic in this
 * codebase already accepts. */
static volatile uint32_t s_read_all_last_us;
static volatile uint32_t s_read_all_min_us = UINT32_MAX;
static volatile uint32_t s_read_all_max_us;
static volatile uint32_t s_read_all_count;
static volatile uint64_t s_read_all_sum_us; /* for the running mean */

void MAX31856_get_read_all_stats(uint32_t *last_us, uint32_t *min_us, uint32_t *max_us,
                                 uint32_t *count, uint32_t *mean_us)
{
    uint32_t n = s_read_all_count;
    if (last_us) *last_us = s_read_all_last_us;
    if (min_us) *min_us = (n == 0) ? 0 : s_read_all_min_us;
    if (max_us) *max_us = s_read_all_max_us;
    if (count) *count = n;
    if (mean_us) *mean_us = (n == 0) ? 0 : (uint32_t)(s_read_all_sum_us / n);
}

esp_err_t MAX31856_read_all(MAX31856BusClass *bus,
                            MAX31856Reading *out,
                            size_t max_readings,
                            size_t *out_count)
{
    if (!bus || !out || max_readings == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!bus->initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    size_t count = 0;
    esp_err_t first_err = ESP_OK;

    /* Configuration read-back (MED-1) runs first and outside the latency stats
     * below, which measure only the temperature burst reads. Each channel's
     * check takes only that channel's leaf lock. */
    uint32_t now_ms = (uint32_t)hal_time_now_ms();
    for (uint8_t i = 0; i < MAX31856_CHANNEL_COUNT; ++i) {
        MAX31856Class *lch = MAX31856_bus_channel(bus, i);
        if (lch) {
            (void)MAX31856_live_check(lch, now_ms);
        }
    }

    uint64_t start_us = hal_time_now_us();

    for (uint8_t i = 0; i < MAX31856_CHANNEL_COUNT && count < max_readings; ++i) {
        MAX31856Class *ch = MAX31856_bus_channel(bus, i);
        if (!ch) {
            continue; /* never came up; the caller reports it as absent, not as 0 degC */
        }
        esp_err_t err = MAX31856_read(ch, &out[count]);
        if (err != ESP_OK && first_err == ESP_OK) {
            first_err = err;
        }
        ++count;
    }

    uint32_t elapsed_us = (uint32_t)(hal_time_now_us() - start_us);
    s_read_all_last_us = elapsed_us;
    if (elapsed_us < s_read_all_min_us) {
        s_read_all_min_us = elapsed_us;
    }
    if (elapsed_us > s_read_all_max_us) {
        s_read_all_max_us = elapsed_us;
    }
    s_read_all_sum_us += elapsed_us;
    s_read_all_count++;

    if (out_count) {
        *out_count = count;
    }
    return first_err;
}

esp_err_t MAX31856_read_faults(MAX31856Class *ch, uint8_t *out_sr, uint8_t *out_mask)
{
    if (!ch) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!max31856_ready(ch)) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!max31856_lock(ch)) {
        return ESP_ERR_TIMEOUT;
    }

    uint8_t sr = 0;
    esp_err_t err = max31856_read_burst(ch, MAX31856_REG_SR, &sr, 1);
    if (err == ESP_OK) {
        max31856_log_faults(ch, sr);
        if (out_sr) {
            *out_sr = sr;
        }
    } else if (out_sr) {
        *out_sr = 0;
    }

    /* MASK comes from the shadow rather than a second transaction: it only
     * ever changes through MAX31856_set_fault_mask/MAX31856_write_reg, both of
     * which update the shadow under this same mutex. */
    if (out_mask) {
        *out_mask = ch->mask_shadow;
    }

    max31856_unlock(ch);
    return err;
}

esp_err_t MAX31856_clear_faults(MAX31856Class *ch)
{
    if (!ch) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!max31856_ready(ch)) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!max31856_lock(ch)) {
        return ESP_ERR_TIMEOUT;
    }

    /* ZR-33: the write below carries the CR0 shadow, CMODE included; with an
     * unconfirmed configuration that could start conversions under the old CR1. */
    if (ch->cfg_unconfirmed) {
        max31856_unlock(ch);
        return ESP_ERR_INVALID_STATE;
    }

    if (!(ch->cr0_shadow & MAX31856_CR0_FAULT_INT)) {
        /* Comparator mode. FAULTCLR "has no effect in comparator mode"; the
         * status bits track the condition and drop on their own. Say so once
         * at DEBUG and still write the bit, so the command is never silently
         * a no-op from the caller's point of view. */
        ESP_LOGD(TAG, "ch%u: FAULTCLR in comparator mode has no effect; faults self-clear",
                 ch->channel);
    }

    /* Like 1SHOT, FAULTCLR self-clears and must not enter the shadow. */
    esp_err_t err = max31856_write_u8(ch, MAX31856_REG_CR0,
                                      (uint8_t)(ch->cr0_shadow | MAX31856_CR0_FAULTCLR));
    if (err == ESP_OK) {
        /* Let the next real fault log again. */
        ch->logged_fault_status = 0u;
    }

    max31856_unlock(ch);
    return err;
}

bool MAX31856_fault_pin_asserted(const MAX31856Class *ch)
{
    if (!ch || !ch->initialized || ch->fault_gpio < 0) {
        return false;
    }
    return gpio_get_level((gpio_num_t)ch->fault_gpio) == 0; /* active low */
}

uint32_t MAX31856_conversion_time_ms(MAX31856Class *ch, bool one_shot)
{
    if (!ch || !max31856_ready(ch)) {
        return 0;
    }
    if (!max31856_lock(ch)) {
        return 0; /* documented "0 means unknown"; a wedged lock is exactly that */
    }
    uint32_t ms = max31856_conv_ms(ch, one_shot);
    max31856_unlock(ch);
    return ms;
}

/* --- Live configuration read-back -------------------------------------- */

MAX31856LiveCheckResult MAX31856_live_check(MAX31856Class *ch, uint32_t now_ms)
{
    if (!ch || !max31856_ready(ch)) {
        return MAX31856_LIVE_NOT_DUE;
    }
    if (!max31856_lock(ch)) {
        return MAX31856_LIVE_SPI_ERROR;
    }
    /* ZR-24: an unconfirmed configuration is checked on the next call, not at
     * the next 5 s slot (a pending suspect still waits its 100 ms recheck). */
    const bool force_due = ch->cfg_unconfirmed && !max31856_repair_backoff(ch); /* ZR-32 */
    if (!ch->live_armed && !force_due) {
        ch->live_armed = true;
        ch->live_next_due_ms = now_ms + MAX31856_LIVE_CHECK_INTERVAL_MS;
        max31856_unlock(ch);
        return MAX31856_LIVE_NOT_DUE;
    }
    if (!(force_due && !ch->live_suspect) && (int32_t)(now_ms - ch->live_next_due_ms) < 0) {
        max31856_unlock(ch);
        return MAX31856_LIVE_NOT_DUE;
    }
    ch->live_next_due_ms = now_ms + MAX31856_LIVE_CHECK_INTERVAL_MS;

    uint8_t live[3]; /* CR0, CR1, MASK */
    esp_err_t err = max31856_read_burst(ch, MAX31856_REG_CR0, live, sizeof(live));
    if (err != ESP_OK) {
        /* REVIEW_ALL_FIXES L4: an unreadable re-check confirms nothing, but it also refutes
         * nothing: keep the suspect stage, same as the lock-failure path above. */
        max31856_unlock(ch);
        return MAX31856_LIVE_SPI_ERROR;
    }

    const uint8_t cr0_ignore = (uint8_t)(MAX31856_CR0_ONESHOT | MAX31856_CR0_FAULTCLR);
    bool match = ((live[0] & ~cr0_ignore) == (ch->cr0_shadow & ~cr0_ignore)) &&
                 (live[1] == ch->cr1_shadow) &&
                 ((live[2] & MAX31856_MASK_ALL) == (ch->mask_shadow & MAX31856_MASK_ALL));
    if (match) {
        ch->live_suspect = false;
        if (ch->cfg_unconfirmed) {
            /* ZR-37: the skipped configure/repair dummy read never released ~DRDY;
             * do it now and open a discard window. The flag stays set if it fails. */
            max31856_start_discard(ch, ch->cr0_shadow, ch->cr1_shadow);
            esp_err_t rerr = max31856_discard_pending_result(ch);
            if (rerr != ESP_OK) {
                if (ch->repair_fail_count < MAX31856_REPAIR_COUNT_MAX) {
                    ch->repair_fail_count++;
                }
                max31856_unlock(ch);
                return MAX31856_LIVE_SPI_ERROR;
            }
            ch->cfg_unconfirmed = false;
            /* ZR-31: the part is right but the result was never re-armed (a
             * step-3 write that landed yet reported a timeout). */
            if (ch->cr0_shadow & MAX31856_CR0_CMODE) {
                max31856_arm_result(ch, true);
            } else {
                max31856_disarm_result(ch);
            }
        }
        ch->repair_fail_count = 0u;
        max31856_unlock(ch);
        return MAX31856_LIVE_OK;
    }

    /* A single mismatching read-back may be one corrupted SPI read (EMI), not a
     * reset part. Acting on it drops the good-result history and costs a
     * >=785 ms invalid window, which with sensor_fault_debounce_ticks=1 is a
     * guard-6 trip. So the first mismatch only re-arms a short re-check; a
     * real reset persists and is confirmed by the second read ~100 ms later. */
    if (!ch->live_suspect) {
        ch->live_suspect = true;
        ch->live_next_due_ms = now_ms + MAX31856_LIVE_RECHECK_MS;
        max31856_unlock(ch);
        return MAX31856_LIVE_SUSPECT;
    }
    ch->live_suspect = false;

    /* ZR-32: while repairs keep failing count the episode once per fast try and
     * log at most every 12th pass. */
    const bool quiet = max31856_repair_backoff(ch) && (ch->repair_fail_count % 12u) != 0u;
    if (!max31856_repair_backoff(ch)) {
        ch->live_mismatch_count++;
    }
    if (!quiet) {
        ESP_LOGW(TAG, "ch%u: config read-back CR0=0x%02X CR1=0x%02X MASK=0x%02X, expected "
                 "0x%02X/0x%02X/0x%02X -- part reset? reconfiguring",
                 ch->channel, live[0], live[1], live[2], ch->cr0_shadow, ch->cr1_shadow,
                 ch->mask_shadow);
    }
    /* ZR-30/38: window covers the part's LIVE config as well as the shadows. */
    max31856_start_discard(ch, live[0], live[1]);

    /* Whatever the writes below do, nothing read before them can be trusted as
     * a conversion of the intended configuration: drop the good-result
     * history so age_ms reads UNKNOWN until a fresh conversion lands. */
    ch->has_good_result = false;

    /* Same order as MAX31856_configure(): conversions off, CR1 + MASK while
     * stopped, then CR0 back as shadowed. Shadows are the intended state and
     * are not modified here. */
    const uint8_t cr0_want = (uint8_t)(ch->cr0_shadow & ~cr0_ignore);
    err = max31856_write_u8(ch, MAX31856_REG_CR0, (uint8_t)(cr0_want & ~MAX31856_CR0_CMODE));
    if (err == ESP_OK) {
        err = max31856_write_u8(ch, MAX31856_REG_CR1, ch->cr1_shadow);
    }
    if (err == ESP_OK) {
        err = max31856_write_u8(ch, MAX31856_REG_MASK, ch->mask_shadow);
    }
    if (err == ESP_OK && (cr0_want & MAX31856_CR0_CMODE)) {
        err = max31856_write_u8(ch, MAX31856_REG_CR0, cr0_want);
    }
    if (err == ESP_OK) {
        err = max31856_discard_pending_result(ch); /* ZR-23 */
    }
    if (err == ESP_OK) {
        ch->cfg_unconfirmed = false;
        ch->repair_fail_count = 0u;
        if (cr0_want & MAX31856_CR0_CMODE) {
            max31856_arm_result(ch, true); /* first conversion takes the long timing */
        } else {
            max31856_disarm_result(ch);
        }
    } else {
        /* ZR-32: stay fail-closed (flag stays set) but back off after 3 tries. */
        /* ZR-40: bounded cycle 3..14 keeps the every-12th-pass log rate. */
        if (ch->repair_fail_count >= MAX31856_REPAIR_COUNT_MAX) {
            ch->repair_fail_count = MAX31856_REPAIR_FAST_TRIES;
        } else {
            ch->repair_fail_count++;
        }
        if (!quiet) {
            ESP_LOGE(TAG, "ch%u: reconfigure after mismatch failed: %s", ch->channel,
                     esp_err_to_name(err));
        }
    }
    max31856_unlock(ch);
    return (err == ESP_OK) ? MAX31856_LIVE_RECONFIGURED : MAX31856_LIVE_RECONFIG_FAILED;
}

/* --- Raw register access ----------------------------------------------- */

esp_err_t MAX31856_read_reg(MAX31856Class *ch, uint8_t reg, uint8_t *buf, size_t len)
{
    if (!ch || !buf || len == 0 || len > MAX31856_MAX_BURST_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    /* The address auto-increment runs off the end of the 16-register map into
     * nothing; a debug READ_REG asking for it would fill `buf` with whatever
     * the part clocks out past 0x0F and call it register data. */
    if (reg >= MAX31856_REG_COUNT || (size_t)reg + len > MAX31856_REG_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!max31856_ready(ch)) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!max31856_lock(ch)) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = max31856_read_burst(ch, reg, buf, len);
    max31856_unlock(ch);
    return err;
}

esp_err_t MAX31856_write_reg(MAX31856Class *ch, uint8_t reg, uint8_t value)
{
    if (!ch) {
        return ESP_ERR_INVALID_ARG;
    }
    /* `reg` is documented as the 0Xh read address -- the 0x80 write bit is
     * added below. Anything with bit 7 already set, or past the register map,
     * would land on an address the part does not define. */
    if (reg >= MAX31856_REG_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!max31856_ready(ch)) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!max31856_lock(ch)) {
        return ESP_ERR_TIMEOUT;
    }
    /* ZR-33: a CR0 write that turns conversions on while the configuration is
     * unconfirmed would run them under the old CR1. */
    if (ch->cfg_unconfirmed && (reg & 0x7Fu) == MAX31856_REG_CR0 &&
        (value & (MAX31856_CR0_CMODE | MAX31856_CR0_ONESHOT))) {
        max31856_unlock(ch);
        return ESP_ERR_INVALID_STATE;
    }
    const uint8_t rr = (uint8_t)(reg & 0x7Fu);
    const uint8_t old_cr0 = ch->cr0_shadow;
    const uint8_t old_cr1 = ch->cr1_shadow;
    if (rr == MAX31856_REG_CR0 && (value & MAX31856_CR0_ONESHOT)) {
        /* ZR-46: same window check and DRDY-releasing dummy read as trigger_one_shot. */
        if (max31856_discard_before_deadline(ch)) {
            max31856_unlock(ch);
            return ESP_ERR_NOT_FINISHED;
        }
        esp_err_t derr = max31856_discard_pending_result(ch);
        if (derr != ESP_OK) {
            max31856_unlock(ch);
            return derr;
        }
        ch->discard_active = false;
    }
    esp_err_t err = max31856_write_u8(ch, reg, value);
    if (err == ESP_OK) {
        /* Keep the shadows honest: a debug poke at CR0/CR1/MASK is a real
         * configuration change, and if the driver kept believing its old copy
         * the next read-modify-write (a one-shot trigger, say) would quietly
         * undo it. The self-clearing bits are stripped for the same reason
         * they are never stored elsewhere. */
        switch (reg & 0x7Fu) {
            case MAX31856_REG_CR0:
                ch->cr0_shadow =
                    (uint8_t)(value & ~(MAX31856_CR0_ONESHOT | MAX31856_CR0_FAULTCLR));
                if ((value & MAX31856_CR0_ONESHOT) || (value & MAX31856_CR0_CMODE)) {
                    max31856_arm_result(ch, true);
                } else {
                    max31856_disarm_result(ch);
                }
                break;
            case MAX31856_REG_CR1:
                ch->cr1_shadow = value;
                break;
            case MAX31856_REG_MASK:
                ch->mask_shadow = value;
                break;
            default:
                break;
        }
        /* ZR-54: fail-safe rule. Any CR0 change other than ONESHOT (CMODE
         * included; the shadow already strips ONESHOT/FAULTCLR) or any CR1
         * change can leave an old-config conversion running or latched, so
         * always open the discard window (before the drain: a drain failure
         * still leaves it open), drop the good result and drain DRDY. */
        const bool changed = (rr == MAX31856_REG_CR0 && ch->cr0_shadow != old_cr0) ||
                             (rr == MAX31856_REG_CR1 && value != old_cr1);
        if (changed) {
            max31856_start_discard(ch, old_cr0, old_cr1);
            ch->has_good_result = false;
            esp_err_t derr = max31856_discard_pending_result(ch);
            if (derr != ESP_OK) {
                ch->cfg_unconfirmed = true; /* ZR-24 */
                max31856_unlock(ch);
                return derr;
            }
        }
    }
    if (err != ESP_OK && (rr == MAX31856_REG_CR0 || rr == MAX31856_REG_CR1)) {
        /* ZR-55: a write reported failed may still have landed (see ZR-31).
         * Protect like a change: window sized from the old shadows and the
         * intended value, drop the good result, mark the config unconfirmed
         * so live_check repairs to the shadow. */
        const uint8_t int_cr0 =
            (rr == MAX31856_REG_CR0)
                ? (uint8_t)(value & ~(MAX31856_CR0_ONESHOT | MAX31856_CR0_FAULTCLR))
                : old_cr0;
        const uint8_t int_cr1 = (rr == MAX31856_REG_CR1) ? value : old_cr1;
        /* ZR-58: an intended value equal to the shadows (no-op, or ONESHOT/
         * FAULTCLR only, already stripped) cannot change the config: no
         * protection needed. */
        if (int_cr0 != old_cr0 || int_cr1 != old_cr1) {
            max31856_start_discard(ch, int_cr0, int_cr1);
            ch->has_good_result = false;
            ch->cfg_unconfirmed = true;
        }
    }
    max31856_unlock(ch);
    return err;
}
