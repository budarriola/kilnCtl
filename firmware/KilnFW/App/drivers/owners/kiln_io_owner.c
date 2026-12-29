#include "kiln_io_owner.h"

/* ROADMAP.md M15 A1: kiln_io_owner.c is THE SX1509 write/config owner -- see
 * SX1509_internal.h's top comment. */
#define SX1509_OWNER_BUILD
#include "SX1509_internal.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "backup_restore_state.h" /* backup_import_restore_in_flight() -- 2026-09-28 A4 review
                                    * follow-up B; see system_mode_gate_blocks_relay() below */
#include "crash_report.h" /* crash_report_has_unacknowledged() -- see relay_on_blocked() below */
#include "danger_mode.h" /* danger_mode_active() -- see relay_on_blocked() below */
#include "heat_interlock.h" /* HEAT_INTERLOCK_REASON_MAX -- previously transitive via ota_http.h */
#include "ota_state.h" /* ota_http_heat_blocked_by_update() -- see relay_on_blocked() below */
#include "owner_slot_pool.h"
#include "relay_authority.h" /* relay_authority_heat_run_active() -- see system_mode_gate_blocks_relay() below */
#include "relay_off_tracker.h" /* ON-to-OFF times for the on/off min_off_s hold -- see owner_task() */
#include "stack_margin.h"
#include "system_mode_gate.h" /* SYS_ACTION_RAW_RELAY_DEBUG_WRITE -- see relay_on_blocked() below */

static const char *TAG = "kiln_io_owner";

#define KILN_IO_OWNER_QUEUE_LEN 8

/* How long a producer waits for the owner task to answer once its command
 * is queued -- not the owner task's own receive timeout (it has no other
 * periodic duty, so it blocks portMAX_DELAY on the queue itself).
 *
 * 2026-08-24: this used to be commented "generous against a slow I2C bus
 * stall", which was backwards -- SX1509.c's own SX1509_LOCK_TIMEOUT_MS is
 * 6000ms (SX1509_TIMEOUT_MS * (I2C_WRITE_RETRY_ATTEMPTS + 1)), thirty times
 * this value, so a stalled bus was exactly the condition this timeout could
 * not survive. Kept at 200ms anyway, now that giving up here can no longer
 * corrupt memory (see owner_slot_pool.h and post_and_wait() below) --
 * 200ms is chosen on responsiveness grounds instead:
 *   - rules_task.c's control loop ticks every RULES_TASK_TICK_MS (1000ms)
 *     and force-drives relays off if its OWN tick goes stale for
 *     RULES_WATCHDOG_STALE_MS (5000ms, rules_task.c). A 200ms fail-fast
 *     keeps a single stalled-bus tick well under a fifth of that budget;
 *     6000ms would blow through it on the very first stall.
 *   - the RTC watchdog's own timeout (RTC_WATCHDOG_TIMEOUT_MS, rtc_watchdog.h)
 *     is 20000ms -- 200ms is noise against it either way, but 6000ms spent
 *     blocked inside a single HTTP handler call is not.
 *   - a dashboard_http.c /api/relay request blocking for 200ms is
 *     imperceptible; blocking for 6000ms would read as a hung UI.
 * A producer that times out still treats the result exactly like an I2C
 * failure -- fail closed, never "assume it worked" (this header's own doc
 * comment) -- that behavior is unchanged, only what a timeout is now safe
 * to mean has changed. */
#define KILN_IO_OWNER_WAIT_MS 200

/* Slot pool sized to the command queue depth: the queue can never hold more
 * than KILN_IO_OWNER_QUEUE_LEN commands in flight at once (post_and_wait()
 * only ever enqueues one at a time per call, and a non-blocking xQueueSend
 * fails outright once the queue is full), so this can never be exhausted by
 * legitimate concurrent traffic -- see owner_slot_pool.h's alloc() doc
 * comment. */
#define KILN_IO_OWNER_SLOT_COUNT KILN_IO_OWNER_QUEUE_LEN

typedef enum {
    CMD_SET_RELAY,
    CMD_SET_RELAY_MASK,
    CMD_SET_RELAY_MASK_COMMISSIONING,
    CMD_SET_RELAY_MASK_AUTHORIZED,
    CMD_SET_IO,
    CMD_SET_IO_DIR,
    CMD_ALL_RELAYS_OFF,
    CMD_READ,
    CMD_SX_WRITE_REG,
    CMD_SX_READ_REG,
    CMD_SX_SET_DIR,
    CMD_SX_SET_PULLUP,
    CMD_SX_SET_OPENDRAIN,
    CMD_SX_SET_DEBOUNCE,
    CMD_SX_SET_INT_MASK,
    CMD_SX_LED_DRIVER,
    CMD_SX_RESET,
    CMD_SX_SCAN,
} cmd_type_t;

/* One result shape big enough for whichever command produced it -- queue
 * entries and result slots are both small, fixed-size, and stack-allocated
 * by the caller (never heap), same discipline as every other FreeRTOS queue
 * in this codebase. */
typedef struct {
    esp_err_t err;                 /* raw esp_err_t from the driver call, when relevant */
    kiln_io_owner_relay_result_t relay_result;
    kiln_io_owner_sx_result_t sx_result;
    uint32_t safety_sources;
    kiln_io_state_t read_state;
    uint8_t sx_buf[16];
    size_t sx_len;
} owner_result_t;

typedef struct {
    cmd_type_t type;
    uint32_t off_epoch; /* kiln_io_relay_off_epoch() sampled when an AUTHORIZED command was posted;
                         * a later all-off makes a still-queued ON stale (LOW-3) */
    int slot; /* index into s_slots[] -- module-owned result storage and
               * semaphore, assigned by post_and_wait() via
               * owner_slot_pool_alloc(). Never a pointer into the caller's
               * stack -- see owner_slot_pool.h's top comment for why. */
    union {
        struct { uint8_t relay; bool on; } set_relay;
        struct { uint8_t mask, value; } set_relay_mask;
        struct { uint8_t index; bool level; } set_io;
        struct { uint8_t index; bool input, pullup; } set_io_dir;
        struct { uint8_t reg, value; } sx_write_reg;
        struct { uint8_t reg; size_t len; } sx_read_reg;
        struct { uint16_t mask; } sx_mask16;
        struct { uint16_t mask; uint8_t config; } sx_set_debounce;
        struct { uint16_t mask; uint32_t sense; } sx_set_int_mask;
        struct { uint8_t pin; bool enable; uint8_t intensity; } sx_led_driver;
        struct { bool hard; } sx_reset;
        struct { size_t max_found; } sx_scan;
    } args;
} owner_cmd_t;

static QueueHandle_t s_cmd_queue;
static TaskHandle_t s_task_handle; /* DRAM_PSRAM_PLAN.md Phase 0 (4.2): stack_margin_register() target */
static kiln_io_t *s_io;
static SafetyLinkClass *s_safety;

/* ---- Module-owned result-slot pool -- see owner_slot_pool.h's top comment
 * for the full invariant and why this replaced a per-call stack-allocated
 * result/semaphore pair. Storage is `static`, so it is never freed and
 * never means something else after a client gives up -- only WHICH command
 * currently owns a slot changes, tracked by s_slot_refcount[] via
 * owner_slot_pool_alloc()/_release(), both always called with s_slot_lock
 * held. ---- */
typedef struct {
    owner_result_t result;
    StaticSemaphore_t sem_storage;
    SemaphoreHandle_t sem;
} owner_slot_t;

static owner_slot_t s_slots[KILN_IO_OWNER_SLOT_COUNT];
static uint8_t s_slot_refcount[KILN_IO_OWNER_SLOT_COUNT];
static SemaphoreHandle_t s_slot_lock;

/* ---- Gate logic -- the one place these checks live now (this header's
 * top comment). Ported from uart_bridge.c's io_relay_on_blocked()/
 * sx_write_reg_refused()/sx_set_dir_touches_relay(), unchanged in
 * substance. ---- */

/* This is the ONE choke point every MANUAL relay-ON command reaches
 * (handle_set_relay()/handle_set_relay_mask() below, called from
 * dashboard_http.c's /api/relay [and, via ui_page_temperature.c, the LCD's
 * manual override] and uart_bridge.c's SET_RELAY/SET_RELAY_MASK) -- so
 * direction B of the mutual OTA interlock ("heating is not allowed during
 * updates", the OWNER's requirement) is enforced here rather than in any of
 * those three callers, none of which need to change or even know this
 * exists. Checked AFTER the existing safety-fault gate (relay_authority_
 * on_blocked() -- unchanged, not weakened) so a genuine safety fault is
 * still reported first if both are true.
 *
 * out_sources is left untouched (whatever relay_authority_on_blocked()
 * already wrote, i.e. 0 if it did not block) when refused for THIS reason:
 * an update in progress is not a SAFETY_FAULT_SRC_* bit (safety_link.h), and
 * setting one here would misreport an update-in-progress refusal as a
 * safety-link/thermal/PC fault to a caller reading *out_sources afterward.
 * The specific reason (which processor is updating) is logged here instead,
 * server-side -- dashboard_http.c/uart_bridge.c previously only surfaced the
 * generic KILN_IO_OWNER_RELAY_ERR_SAFETY/"blocked by safety fault" text for
 * ANY refusal from this function, which kept the kiln safe but misreported
 * an update-in-progress refusal as a fault. 2026-08-21: fixed by having this
 * function report WHICH reason it blocked for via *out_updating, so
 * handle_set_relay()/handle_set_relay_mask() below can set the new, distinct
 * KILN_IO_OWNER_RELAY_ERR_UPDATING (kiln_io_owner.h) instead of ERR_SAFETY
 * when this is the reason -- dashboard_http.c and uart_bridge.c each gained a
 * branch on that new value to surface this exact logged reason string to the
 * caller instead of the generic "blocked by safety fault" text.
 *
 * out_updating is set true only when THIS check (the update interlock) is
 * what blocked -- left false (never touched) when relay_authority_on_blocked()
 * already blocked for a real safety-fault reason, so a caller that checks
 * the flag only after seeing "blocked" at all never has to worry about a
 * stale true from a previous call bleeding through: every call site below
 * zero-initializes owner_result_t (memset in owner_task()) before calling
 * this, so the default is always a clean false.
 *
 * out_crash_unack works the same way as out_updating just above, for the
 * SAME reason: 2026-09-15 (docs/audits/
 * manual_relay_readiness_gating_options_2026-09-15.md, option B -- the owner
 * decision) added an unacknowledged-crash-report refusal here, one of the
 * three readiness-gate conditions (readiness_gate.h) that gate a firing/
 * autotune but did not, until now, gate a manual relay-ON. `recovery_mode`
 * and `estop_verified` are DELIBERATELY NOT gated here -- see that audit's
 * sections 5 and 8: recovery mode is exactly when an operator needs manual
 * relay control to diagnose the board, and estop_verified is an
 * operator-confirmed record whose own bench procedure may need a relay
 * energized to set. Reads a cached, no-I/O flag
 * (crash_report_has_unacknowledged()) rather than crash_report_get() itself
 * -- this function runs on owner_task with no lock held across it, but it is
 * still the single choke point for every relay-ON in the system, so it must
 * never block on NVS I/O the way crash_report_get() would.
 *
 * out_mode_blocked works the same as out_updating/out_crash_unack above, for
 * the same reason: docs/SYSTEM_MODE_GATE.md, owner decision 2026-09-25
 * (Q1) -- BLANKET-refuse any manual relay-ON while a firing or autotune run
 * is active, on all three transports that reach this one choke point.
 * Checked LAST, after every gate above, so a more specific refusal (safety
 * fault, update in progress, unacknowledged crash) is still reported first
 * when more than one applies. Unlike the other two, danger_mode_active()
 * above does NOT skip this check -- review fix, 2026-09-25: it is the one
 * gate danger mode does not bypass, so a firing/autotune run still refuses a
 * manual relay-ON even in danger mode (see relay_on_blocked()'s danger-mode
 * branch below). */
/* Owner task only: true while a commissioning engine's own write runs, so the sweep/cal claim does not refuse
 * the engine that holds it. Every other writer sees the claim as a run. */
static bool s_commissioning_write;

static bool system_mode_gate_blocks_relay(void)
{
    /* review fix, 2026-09-25: this used to call profile_executor_get_status()/
     * autotune_engine_is_active() directly, each of which takes that module's
     * own lock (s_exec.lock / s_at.lock). Those same locks are held by
     * profile_executor's/autotune_engine's own tick across their call INTO
     * this file's apply path, which then waits up to KILN_IO_OWNER_WAIT_MS on
     * owner_task -- a lock-order cycle (owner_task -> s_exec.lock/s_at.lock,
     * tick -> owner_task). relay_authority_heat_run_active() is a leaf read
     * under a spinlock with no blocking call inside, so owner_task never
     * takes either module's lock. See relay_authority.c's doc comment above
     * that function for the full picture. */
    bool profile_running = false;
    bool autotune_running = false;
    if (s_commissioning_write) {
        relay_authority_heat_run_active(&profile_running, &autotune_running);
    } else {
        relay_authority_heat_run_active_manual(&profile_running, &autotune_running);
    }

    sys_mode_snapshot_t snap = {0};
    snap.profile_running = profile_running;
    snap.autotune_running = autotune_running;
    /* 2026-09-28, A4 review follow-up B: backup_import_restore_in_flight()
     * is a lock-free atomic read, same choke-point rationale as the two
     * facts above -- safe to call here with no lock held. */
    snap.restore_in_flight = backup_import_restore_in_flight();
    return system_mode_gate_check(SYS_ACTION_RAW_RELAY_DEBUG_WRITE, &snap, NULL, 0);
}

static bool relay_on_blocked(uint32_t *out_sources, bool *out_updating, bool *out_crash_unack,
                              bool *out_mode_blocked)
{
    /* diagnostics page's explicit-accept danger-mode section (danger_mode.h)
     * -- an operator who ticked the accept-risk box gets every gate below
     * skipped, on purpose, so they can bench-test a relay/contactor with
     * nothing fighting the test. This does NOT touch SaftyFW's own
     * contactor: that stays entirely outside this ESP's authority (see
     * danger_mode.h's top comment). Checked first, and logged every time it
     * actually changes the outcome, so "why did this relay turn on during a
     * fault" always has an answer in the log, not just silence.
     *
     * review fix, 2026-09-25: the mode gate (system_mode_gate_blocks_relay(),
     * below) is DELIBERATELY NOT in the bypass list here, unlike the other
     * three -- danger_mode_request_start() (danger_mode.c) only refuses an
     * active PROFILE, never checks autotune, so autotune + danger mode used
     * to let this HTTP route (the one manual-relay path danger mode's own
     * "accept risk" checkbox reaches) energize a relay despite a live
     * autotune run, an owner-decision blanket refusal (Q1) that this danger-
     * mode carve-out was never meant to override. The mode gate is checked
     * even when danger mode is active; the other three gates (safety fault,
     * OTA update in progress, unacknowledged crash) are still bypassed,
     * unchanged from before. */
    if (danger_mode_active()) {
        char skipped_reason[HEAT_INTERLOCK_REASON_MAX];
        if (relay_authority_on_blocked(s_safety, out_sources) ||
            ota_http_heat_blocked_by_update(skipped_reason, sizeof(skipped_reason)) ||
            crash_report_has_unacknowledged()) {
            ESP_LOGW(TAG, "relay-on: danger mode bypassing a gate that would otherwise have blocked this");
        }
        if (system_mode_gate_blocks_relay()) {
            ESP_LOGW(TAG, "relay-on refused even in danger mode: a firing, autotune run, or backup restore "
                          "is active -- manual relay control is not available until it ends");
            if (out_mode_blocked) {
                *out_mode_blocked = true;
            }
            return true;
        }
        return false;
    }
    if (relay_authority_on_blocked(s_safety, out_sources)) {
        return true;
    }
    char reason[HEAT_INTERLOCK_REASON_MAX];
    if (ota_http_heat_blocked_by_update(reason, sizeof(reason))) {
        ESP_LOGW(TAG, "relay-on refused: %s", reason);
        if (out_updating) {
            *out_updating = true;
        }
        return true;
    }
    if (crash_report_has_unacknowledged()) {
        ESP_LOGW(TAG, "relay-on refused: an unacknowledged crash report is stored -- review it on the "
                      "Diagnostics page and acknowledge it before manual relay control");
        if (out_crash_unack) {
            *out_crash_unack = true;
        }
        return true;
    }
    if (system_mode_gate_blocks_relay()) {
        ESP_LOGW(TAG, "relay-on refused: a firing, autotune run, or backup restore is active -- manual "
                      "relay control is not available until it ends");
        if (out_mode_blocked) {
            *out_mode_blocked = true;
        }
        return true;
    }
    return false;
}

/* SX_WRITE_REG policy (RELAYSTEP D2/D3). The raw single-register write cannot be allowed to
 * reach a relay pin: the SX1509 polarity register inverts an output too (data sheet, RegPolarity:
 * "RegData[x] = !IO[x] for both input and output configured IOs"), so writing it closes a relay
 * with no gate; a raw data write moves the pin without the known relay state, the off-time or the
 * owner check (the dedicated commands do all three); a reset opens every relay behind the
 * firmware's back. The dedicated commands (SET_RELAY, ALL_RELAYS_OFF, SX_RESET, SX_SET_*) do
 * those jobs, so this path refuses them. Allow-list: a register not named here is refused.
 *   SX_REG_ALLOW      no effect on the relay pins or on the meaning of any pin
 *   SX_REG_REFUSE     reset/test, clock, misc, level shifter, keypad engine, unknown registers
 *   SX_REG_CHECK_BITS per-pin register: the write may not change the bits in *prot (the caller
 *                     compares with the chip's current byte); the other pins stay usable. */
typedef enum { SX_REG_ALLOW = 0, SX_REG_REFUSE, SX_REG_CHECK_BITS } sx_reg_class_t;

static sx_reg_class_t sx_write_reg_classify(uint8_t reg, uint16_t relay_mask, uint8_t *prot)
{
    *prot = 0;
    /* Pairs (bank B pins 8-15 at the even/lower address, bank A pins 0-7 above it). */
    if ((reg <= SX1509_REG_INT_MASK_A) || reg == SX1509_REG_LED_ENABLE_B || reg == SX1509_REG_LED_ENABLE_A ||
        reg == SX1509_REG_DEBOUNCE_EN_B || reg == SX1509_REG_DEBOUNCE_EN_A ||
        reg == SX1509_REG_HIGH_INPUT_B || reg == SX1509_REG_HIGH_INPUT_A) {
        bool bank_a = (reg <= SX1509_REG_INT_MASK_A) ? ((reg & 1u) != 0u)
                                                     : (reg == SX1509_REG_LED_ENABLE_A || reg == SX1509_REG_DEBOUNCE_EN_A ||
                                                        reg == SX1509_REG_HIGH_INPUT_A); /* B is the lower address of the first group only */
        *prot = bank_a ? (uint8_t)(relay_mask & 0xFFu) : (uint8_t)((relay_mask >> 8) & 0xFFu);
        return *prot ? SX_REG_CHECK_BITS : SX_REG_ALLOW;
    }
    if (reg >= SX1509_REG_SENSE_HIGH_B && reg <= SX1509_REG_SENSE_LOW_A) {
        /* 2 bits per pin: 0x14 pins 12-15, 0x15 pins 8-11, 0x16 pins 4-7, 0x17 pins 0-3 */
        static const uint8_t base_pin[4] = { 12, 8, 4, 0 };
        uint8_t base = base_pin[reg - SX1509_REG_SENSE_HIGH_B];
        for (uint8_t i = 0; i < 4; i++) {
            if (relay_mask & (1u << (base + i))) {
                *prot |= (uint8_t)(3u << (2u * i));
            }
        }
        return *prot ? SX_REG_CHECK_BITS : SX_REG_ALLOW;
    }
    if (reg >= SX1509_REG_INT_SOURCE_B && reg <= SX1509_REG_EVENT_STATUS_A) {
        return SX_REG_ALLOW; /* write-one-to-clear flags */
    }
    if (reg == SX1509_REG_DEBOUNCE_CONFIG) {
        return SX_REG_ALLOW; /* input debounce time only */
    }
    if (reg >= 0x29u && reg <= 0x68u) { /* per-pin LED driver registers: 3 per pin on 0-3 and 8-11, 5 per pin on 4-7 and 12-15 */
        uint8_t pin;
        if (reg < 0x35u)      pin = (uint8_t)((reg - 0x29u) / 3u);
        else if (reg < 0x49u) pin = (uint8_t)(4u + (reg - 0x35u) / 5u);
        else if (reg < 0x55u) pin = (uint8_t)(8u + (reg - 0x49u) / 3u);
        else                  pin = (uint8_t)(12u + (reg - 0x55u) / 5u);
        return (relay_mask & (1u << pin)) ? SX_REG_REFUSE : SX_REG_ALLOW;
    }
    return SX_REG_REFUSE;
}

/* Returns true when the write must be refused. *io_fail: the check needed a chip read and it failed
 * (refused as well; reported as an I/O failure). */
static bool sx_write_reg_refused(uint8_t reg, uint8_t value, bool *io_fail)
{
    *io_fail = false;
    uint8_t prot = 0;
    sx_reg_class_t c = sx_write_reg_classify(reg, kiln_io_relay_pin_mask(), &prot);
    if (c == SX_REG_ALLOW) {
        return false;
    }
    if (c == SX_REG_REFUSE) {
        return true;
    }
    uint8_t cur = 0;
    if (SX1509_read_regs(s_io->exp, reg, &cur, 1) != ESP_OK) {
        *io_fail = true;
        return true;
    }
    if (reg == SX1509_REG_DATA_A || reg == SX1509_REG_DATA_B) {
        /* Never write a 1 to a relay bit, not even an unchanged one: a fail-safe all-off goes around this task and
         * could land between the read above and the write, which would then close the relay again. */
        return ((cur | value) & prot) != 0;
    }
    return ((cur ^ value) & prot) != 0;
}

/* Generalized from the direction-only sx_set_dir_touches_relay() this
 * replaced (audit item, TODO.md "Audit 2026-08-27 -- open items"): SET_DIR
 * was the only one of the "reconfigure a pin's electrical personality"
 * subcommands that actually checked kiln_io_relay_pin_mask() before this
 * fix -- SET_PULLUP, SET_OPENDRAIN and SET_INT_MASK all reached the
 * expander unchecked. None of those three can set RegData (the output
 * latch) high by themselves, so none can directly energize a coil the way
 * SX_WRITE_REG can -- but a relay pin is a dedicated push-pull output
 * (kiln_io.h's top comment) and kiln_io_set_relay_mask()'s whole contract
 * assumes that stays true: switching one to open-drain lets a commanded
 * HIGH float instead of drive, and enabling its interrupt/pull-up fights
 * kiln_io_init's own input-conditioning step for a pin that is never
 * supposed to be an input again. There is no legitimate reason for any of
 * these debug subcommands to touch a relay pin's config, so -- like
 * SET_DIR before it -- the refusal here is unconditional: it does not
 * depend on danger_mode_active() or a safety fault, unlike relay_on_
 * blocked()'s gate on an actual relay-ON command. */
static bool sx_mask_touches_relay(uint16_t mask)
{
    return (mask & kiln_io_relay_pin_mask()) != 0;
}

/* Same unconditional refusal, for IO_CMD_SX_LED_DRIVER (audit item, TODO.md
 * "Audit 2026-08-27 -- open items"). This subcommand PWMs an SX1509 pin --
 * it reprograms the pin's whole output stage (input buffer off, pull-up
 * off, direction=output, then a variable-duty-cycle drive from the part's
 * internal oscillator, see SX1509_led_driver()'s sequence comment) which is
 * meaningless for a mechanical relay coil (EE2-12NUH pilot relays,
 * docs/HARDWARE.md / ROADMAP.md -- on/off only, nothing downstream expects
 * or can use a duty cycle) and, worse, silently takes the pin's drive away
 * from kiln_io_set_relay_mask()'s simple push-pull write. Before this fix
 * this path had FOUR compounding gaps the two neighbouring subcommands
 * (SX_WRITE_REG/SX_SET_DIR, both correct) did not: no safety gate, no
 * ownership gate, no Relay2<->Relay4 remap, and it never updated
 * relay_shadow -- so the dashboard/LCD would keep reporting a coil OFF
 * while the LED driver silently drove it. Refusing entirely on a relay pin
 * (rather than gating it the way an ordinary relay-ON command is gated)
 * makes all four moot at once: there is no relay-shadow update to forget
 * and no remap to apply when the command never reaches a relay pin. */
static bool sx_led_driver_touches_relay(uint8_t pin)
{
    return (kiln_io_relay_pin_mask() & (uint16_t)(1u << pin)) != 0;
}

/* ---- Owner task -- the only code that ever calls kiln_io_ or SX1509_ functions below ---- */

static void handle_set_relay(const owner_cmd_t *cmd, owner_result_t *r)
{
    uint8_t relay = cmd->args.set_relay.relay;
    bool on = cmd->args.set_relay.on;

    if (relay < 1 || relay > KILN_IO_RELAY_COUNT) {
        r->relay_result = KILN_IO_OWNER_RELAY_ERR_RANGE;
        return;
    }
    if (relay_authority_manual_blocked_by_owner(relay)) {
        r->relay_result = KILN_IO_OWNER_RELAY_ERR_OWNED;
        return;
    }
    if (on) {
        bool updating = false;
        bool crash_unack = false;
        bool mode_blocked = false;
        if (relay_on_blocked(&r->safety_sources, &updating, &crash_unack, &mode_blocked)) {
            r->relay_result = updating       ? KILN_IO_OWNER_RELAY_ERR_UPDATING
                               : crash_unack  ? KILN_IO_OWNER_RELAY_ERR_CRASH_UNACK
                               : mode_blocked ? KILN_IO_OWNER_RELAY_ERR_RUNNING
                                              : KILN_IO_OWNER_RELAY_ERR_SAFETY;
            return;
        }
    }
    r->err = kiln_io_set_relay(s_io, relay, on);
    if (r->err == ESP_OK) {
        relay_off_tracker_note_write((uint8_t)(1u << (relay - 1u)), on ? (uint8_t)(1u << (relay - 1u)) : 0u);
    }
    r->relay_result = (r->err == ESP_OK) ? KILN_IO_OWNER_RELAY_OK : KILN_IO_OWNER_RELAY_ERR_IO_FAIL;
}

static void handle_set_relay_mask(const owner_cmd_t *cmd, owner_result_t *r)
{
    uint8_t mask = cmd->args.set_relay_mask.mask;
    uint8_t value = cmd->args.set_relay_mask.value;

    for (uint8_t ri = 1; ri <= KILN_IO_RELAY_COUNT; ri++) {
        if ((mask & (1u << (ri - 1u))) && relay_authority_manual_blocked_by_owner(ri)) {
            r->relay_result = KILN_IO_OWNER_RELAY_ERR_OWNED;
            return;
        }
    }
    bool any_on = (mask & value) != 0;
    if (any_on) {
        bool updating = false;
        bool crash_unack = false;
        bool mode_blocked = false;
        if (relay_on_blocked(&r->safety_sources, &updating, &crash_unack, &mode_blocked)) {
            r->relay_result = updating       ? KILN_IO_OWNER_RELAY_ERR_UPDATING
                               : crash_unack  ? KILN_IO_OWNER_RELAY_ERR_CRASH_UNACK
                               : mode_blocked ? KILN_IO_OWNER_RELAY_ERR_RUNNING
                                              : KILN_IO_OWNER_RELAY_ERR_SAFETY;
            return;
        }
    }
    r->err = kiln_io_set_relay_mask(s_io, mask, value);
    if (r->err == ESP_OK) {
        relay_off_tracker_note_write(mask, value);
    }
    r->relay_result = (r->err == ESP_OK) ? KILN_IO_OWNER_RELAY_OK : KILN_IO_OWNER_RELAY_ERR_IO_FAIL;
}

static void owner_task(void *arg)
{
    (void)arg;

    for (;;) {
        owner_cmd_t cmd;
        if (xQueueReceive(s_cmd_queue, &cmd, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        owner_result_t r;
        memset(&r, 0, sizeof(r));
        r.err = ESP_FAIL;

        switch (cmd.type) {
        case CMD_SET_RELAY:
            handle_set_relay(&cmd, &r);
            break;
        case CMD_SET_RELAY_MASK:
        case CMD_SET_RELAY_MASK_COMMISSIONING:
            s_commissioning_write = (cmd.type == CMD_SET_RELAY_MASK_COMMISSIONING);
            handle_set_relay_mask(&cmd, &r);
            s_commissioning_write = false;
            break;
        case CMD_SET_RELAY_MASK_AUTHORIZED:
            /* No ownership/safety gate -- see kiln_io_owner.h's top comment.
             * The caller (profile_executor.c/autotune_engine.c) already
             * applied its own zone-level gate before posting this. */
            {
                bool stale = false;
                uint8_t auth_value = cmd.args.set_relay_mask.value;
                /* LOW-D: the epoch is compared under the kiln_io lock. */
                r.err = kiln_io_set_relay_mask_if_epoch(s_io, cmd.args.set_relay_mask.mask, auth_value,
                                                        cmd.off_epoch, &stale);
                if (stale) {
                    /* LOW-3: a fail-safe all-off ran after this was posted (the caller may have
                     * timed out and moved on). Never close a relay on its behalf; the OFF bits
                     * of the mask are still safe to write. */
                    auth_value = 0;
                    ESP_LOGW(TAG, "stale AUTHORIZED relay command dropped to OFF (all-off ran since the caller decided)");
                }
                if (r.err == ESP_OK) {
                    relay_off_tracker_note_write(cmd.args.set_relay_mask.mask, auth_value);
                    if (stale && cmd.args.set_relay_mask.value != 0) {
                        r.err = ESP_ERR_INVALID_STATE; /* the requested ON did not happen */
                    }
                }
            }
            break;
        case CMD_SET_IO:
            r.err = kiln_io_set_io(s_io, cmd.args.set_io.index, cmd.args.set_io.level);
            break;
        case CMD_SET_IO_DIR:
            r.err = kiln_io_set_io_dir(s_io, cmd.args.set_io_dir.index, cmd.args.set_io_dir.input,
                                       cmd.args.set_io_dir.pullup);
            break;
        case CMD_ALL_RELAYS_OFF:
            r.err = kiln_io_all_relays_off(s_io);
            if (r.err == ESP_OK) {
                relay_off_tracker_note_write(0xFFu, 0u);
            }
            break;
        case CMD_READ:
            r.err = kiln_io_read(s_io, &r.read_state);
            break;
        case CMD_SX_WRITE_REG:
            {
                bool chk_io_fail = false;
                if (sx_write_reg_refused(cmd.args.sx_write_reg.reg, cmd.args.sx_write_reg.value, &chk_io_fail)) {
                    r.sx_result = chk_io_fail ? KILN_IO_OWNER_SX_IO_FAIL : KILN_IO_OWNER_SX_REFUSED_REGISTER;
                    if (chk_io_fail) {
                        r.err = ESP_FAIL;
                    }
                    break;
                }
            }
            r.err = SX1509_write_reg(s_io->exp, cmd.args.sx_write_reg.reg, cmd.args.sx_write_reg.value);
            r.sx_result = (r.err == ESP_OK) ? KILN_IO_OWNER_SX_OK : KILN_IO_OWNER_SX_IO_FAIL;
            break;
        case CMD_SX_READ_REG:
            r.sx_len = cmd.args.sx_read_reg.len;
            r.err = SX1509_read_regs(s_io->exp, cmd.args.sx_read_reg.reg, r.sx_buf, r.sx_len);
            break;
        case CMD_SX_SET_DIR:
            if (sx_mask_touches_relay(cmd.args.sx_mask16.mask)) {
                r.sx_result = KILN_IO_OWNER_SX_REFUSED_RELAY;
                break;
            }
            r.err = SX1509_set_dir(s_io->exp, cmd.args.sx_mask16.mask);
            r.sx_result = (r.err == ESP_OK) ? KILN_IO_OWNER_SX_OK : KILN_IO_OWNER_SX_IO_FAIL;
            break;
        case CMD_SX_SET_PULLUP:
            if (sx_mask_touches_relay(cmd.args.sx_mask16.mask)) {
                r.sx_result = KILN_IO_OWNER_SX_REFUSED_RELAY;
                break;
            }
            r.err = SX1509_set_pullup(s_io->exp, cmd.args.sx_mask16.mask);
            r.sx_result = (r.err == ESP_OK) ? KILN_IO_OWNER_SX_OK : KILN_IO_OWNER_SX_IO_FAIL;
            break;
        case CMD_SX_SET_OPENDRAIN:
            if (sx_mask_touches_relay(cmd.args.sx_mask16.mask)) {
                r.sx_result = KILN_IO_OWNER_SX_REFUSED_RELAY;
                break;
            }
            r.err = SX1509_set_open_drain(s_io->exp, cmd.args.sx_mask16.mask);
            r.sx_result = (r.err == ESP_OK) ? KILN_IO_OWNER_SX_OK : KILN_IO_OWNER_SX_IO_FAIL;
            break;
        case CMD_SX_SET_DEBOUNCE:
            /* Not part of this audit item -- debounce is purely input-edge
             * timing config, meaningless (and inert) on a pin configured as
             * an output, so it cannot affect a relay pin's drive state even
             * when aimed at one. Left ungated on purpose, unlike its three
             * siblings above. */
            r.err = SX1509_set_debounce(s_io->exp, cmd.args.sx_set_debounce.mask,
                                        cmd.args.sx_set_debounce.config);
            break;
        case CMD_SX_SET_INT_MASK:
            if (sx_mask_touches_relay(cmd.args.sx_set_int_mask.mask)) {
                r.sx_result = KILN_IO_OWNER_SX_REFUSED_RELAY;
                break;
            }
            r.err = SX1509_set_interrupt(s_io->exp, cmd.args.sx_set_int_mask.mask,
                                         cmd.args.sx_set_int_mask.sense);
            r.sx_result = (r.err == ESP_OK) ? KILN_IO_OWNER_SX_OK : KILN_IO_OWNER_SX_IO_FAIL;
            break;
        case CMD_SX_LED_DRIVER:
            if (sx_led_driver_touches_relay(cmd.args.sx_led_driver.pin)) {
                r.sx_result = KILN_IO_OWNER_SX_REFUSED_RELAY;
                break;
            }
            r.err = SX1509_led_driver(s_io->exp, cmd.args.sx_led_driver.pin, cmd.args.sx_led_driver.enable,
                                      cmd.args.sx_led_driver.intensity);
            r.sx_result = (r.err == ESP_OK) ? KILN_IO_OWNER_SX_OK : KILN_IO_OWNER_SX_IO_FAIL;
            break;
        case CMD_SX_RESET:
            /* A reset -- soft OR hard -- is a POR: every pin goes back to being an
             * input, which de-energizes every relay coil. kiln_io_reset_and_reinit()
             * does the reset under the kiln_io lock, then K7-03's verified re-init
             * (relay pins back to outputs, all latched OFF), restores the user's
             * IO_1..IO_7 config (K7 LOW-1) and keeps relay_shadow / the off-tracker
             * honest on every path (K7 HIGH-1, LOW-5). On failure the board stays
             * not-initialised (relay ON refused) and the error is returned. No
             * safety/ownership gate is needed (same as CMD_ALL_RELAYS_OFF): a reset
             * can only ever turn relays OFF, never on. */
            r.err = kiln_io_reset_and_reinit(s_io, cmd.args.sx_reset.hard);
            if (r.err == ESP_OK) {
                relay_off_tracker_note_write(0xFFu, 0u);
                ESP_LOGI(TAG, "io: SX_RESET (%s) -- expander POR, re-initialised, all relays off",
                         cmd.args.sx_reset.hard ? "hard" : "soft");
            }
            break;
        case CMD_SX_SCAN: {
            uint8_t found[SX1509_ADDR_COUNT];
            size_t count = 0;
            r.err = SX1509_scan(s_io->exp->bus, found, sizeof(found), &count);
            if (r.err == ESP_OK) {
                if (count > cmd.args.sx_scan.max_found) {
                    count = cmd.args.sx_scan.max_found;
                }
                memcpy(r.sx_buf, found, count);
                r.sx_len = count;
            }
            break;
        }
        }

        /* Write into the module-owned slot (never the caller's stack -- see
         * owner_slot_pool.h) and give its semaphore first, exactly as
         * before; only what happens AFTER differs. */
        owner_slot_t *slot = &s_slots[cmd.slot];
        slot->result = r;
        xSemaphoreGive(slot->sem);

        /* Release the owner's half of this slot's two-sided hold (owner_
         * slot_pool.h's INVARIANT). Whichever side -- this one, or the
         * client giving up on timeout in post_and_wait() -- calls release()
         * SECOND is the one that actually frees the slot, so the order
         * between "client gave up" and "owner finished" never matters:
         *   - if the client already timed out (its own release already ran,
         *     refcount already 1), THIS call brings it to 0: this owner
         *     task is the one that must drain the semaphore `give` above
         *     (nobody is left to collect it) and reset the slot before it
         *     can look free.
         *   - if the client is still waiting, THIS call only brings it to 2
         *     -> 1; the client's own post-Take release (below) is what
         *     frees it, AFTER it has already copied the result out. */
        xSemaphoreTake(s_slot_lock, portMAX_DELAY);
        bool free_now = owner_slot_pool_release(s_slot_refcount, KILN_IO_OWNER_SLOT_COUNT, cmd.slot);
        if (free_now) {
            xSemaphoreTake(slot->sem, 0); /* drain a Give() nobody ever collected */
            memset(&slot->result, 0, sizeof(slot->result));
        }
        xSemaphoreGive(s_slot_lock);
    }
}

esp_err_t kiln_io_owner_start(kiln_io_t *io, SafetyLinkClass *safety)
{
    if (!io || !io->exp) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!safety) {
        ESP_LOGW(TAG, "starting with no safety link -- all relay-ON commands will be refused "
                      "until one is wired in (safety wins, see docs/SAFETY_MODEL.md)");
    }

    s_io = io;
    s_safety = safety;

    s_slot_lock = xSemaphoreCreateMutex();
    if (!s_slot_lock) {
        return ESP_ERR_NO_MEM;
    }
    for (size_t i = 0; i < KILN_IO_OWNER_SLOT_COUNT; i++) {
        s_slots[i].sem = xSemaphoreCreateBinaryStatic(&s_slots[i].sem_storage);
        if (!s_slots[i].sem) {
            vSemaphoreDelete(s_slot_lock);
            s_slot_lock = NULL;
            return ESP_ERR_NO_MEM;
        }
    }

    s_cmd_queue = xQueueCreate(KILN_IO_OWNER_QUEUE_LEN, sizeof(owner_cmd_t));
    if (!s_cmd_queue) {
        return ESP_ERR_NO_MEM;
    }

    BaseType_t created = xTaskCreatePinnedToCore(owner_task, "kiln_io_owner", 4096, NULL, 5, &s_task_handle,
                                                 tskNO_AFFINITY);
    if (created != pdPASS) {
        vQueueDelete(s_cmd_queue);
        s_cmd_queue = NULL;
        return ESP_ERR_NO_MEM;
    }
    /* DRAM_PSRAM_PLAN.md Phase 0 (4.2): registration only, no size change --
     * only reached with a real handle since the failure branch above already
     * returned. 4096 must match the xTaskCreatePinnedToCore() literal above. */
    stack_margin_register("kiln_io_owner", &s_task_handle, 4096);
    return ESP_OK;
}

/* ---- Generic post-and-wait, shared by every producer below ----
 *
 * INVARIANT (owner_slot_pool.h): the result this function reads on success,
 * and the semaphore it waits on, live in s_slots[] -- module-owned static
 * storage, never this function's own stack frame. Giving up on timeout
 * therefore cannot destroy anything the owner task still holds a pointer
 * to; owner_slot_pool_release() below only decides WHEN the slot becomes
 * available for a future command, not whether it is safe to write into
 * right now (it always is). */
static bool post_and_wait(owner_cmd_t *cmd, owner_result_t *result)
{
    memset(result, 0, sizeof(*result));
    result->err = ESP_ERR_INVALID_STATE; /* fail closed if the owner never answers */

    if (!s_cmd_queue) {
        return false;
    }

    xSemaphoreTake(s_slot_lock, portMAX_DELAY);
    int idx = owner_slot_pool_alloc(s_slot_refcount, KILN_IO_OWNER_SLOT_COUNT);
    xSemaphoreGive(s_slot_lock);
    if (idx < 0) {
        /* Cannot happen with a healthy queue -- see KILN_IO_OWNER_SLOT_COUNT's
         * doc comment -- but fail closed exactly like a full queue would. */
        ESP_LOGW(TAG, "owner slot pool exhausted -- treating as failed");
        return false;
    }
    cmd->slot = idx;

    bool ok = false;
    if (xQueueSend(s_cmd_queue, cmd, 0) == pdTRUE) {
        ok = xSemaphoreTake(s_slots[idx].sem, pdMS_TO_TICKS(KILN_IO_OWNER_WAIT_MS)) == pdTRUE;
        if (ok) {
            *result = s_slots[idx].result; /* safe: read before this side's own release below */
        } else {
            ESP_LOGW(TAG, "owner task did not answer within %ums -- treating as failed",
                     (unsigned)KILN_IO_OWNER_WAIT_MS);
        }

        xSemaphoreTake(s_slot_lock, portMAX_DELAY);
        bool free_now = owner_slot_pool_release(s_slot_refcount, KILN_IO_OWNER_SLOT_COUNT, idx);
        if (free_now) {
            xSemaphoreTake(s_slots[idx].sem, 0); /* drain a Give() nobody ever collected */
            memset(&s_slots[idx].result, 0, sizeof(s_slots[idx].result));
        }
        xSemaphoreGive(s_slot_lock);
    } else {
        /* Never queued -- the owner task will never see this command and so
         * will never call its half of the release. Release both halves
         * ourselves right now so the slot doesn't leak forever. */
        xSemaphoreTake(s_slot_lock, portMAX_DELAY);
        owner_slot_pool_release(s_slot_refcount, KILN_IO_OWNER_SLOT_COUNT, idx);
        owner_slot_pool_release(s_slot_refcount, KILN_IO_OWNER_SLOT_COUNT, idx);
        xSemaphoreGive(s_slot_lock);
    }

    return ok;
}

/* ---- MANUAL producers ---- */

kiln_io_owner_relay_result_t kiln_io_owner_command_set_relay(uint8_t relay, bool on,
                                                              uint32_t *out_safety_sources)
{
    owner_cmd_t cmd = { .type = CMD_SET_RELAY, .args.set_relay = { .relay = relay, .on = on } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return KILN_IO_OWNER_RELAY_ERR_TIMEOUT;
    }
    if (out_safety_sources) {
        *out_safety_sources = r.safety_sources;
    }
    return r.relay_result;
}

kiln_io_owner_relay_result_t kiln_io_owner_command_set_relay_mask(uint8_t mask, uint8_t value,
                                                                   uint32_t *out_safety_sources)
{
    owner_cmd_t cmd = { .type = CMD_SET_RELAY_MASK,
                        .args.set_relay_mask = { .mask = mask, .value = value } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return KILN_IO_OWNER_RELAY_ERR_TIMEOUT;
    }
    if (out_safety_sources) {
        *out_safety_sources = r.safety_sources;
    }
    return r.relay_result;
}

kiln_io_owner_relay_result_t kiln_io_owner_command_set_relay_mask_commissioning(uint8_t mask, uint8_t value,
                                                                                  uint32_t *out_safety_sources)
{
    owner_cmd_t cmd = { .type = CMD_SET_RELAY_MASK_COMMISSIONING,
                        .args.set_relay_mask = { .mask = mask, .value = value } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return KILN_IO_OWNER_RELAY_ERR_TIMEOUT;
    }
    if (out_safety_sources) {
        *out_safety_sources = r.safety_sources;
    }
    return r.relay_result;
}

/* ---- AUTHORIZED producer ---- */

esp_err_t kiln_io_owner_command_set_relay_mask_authorized(uint8_t mask, uint8_t value)
{
    return kiln_io_owner_command_set_relay_mask_authorized_since(mask, value, kiln_io_relay_off_epoch());
}

esp_err_t kiln_io_owner_command_set_relay_mask_authorized_since(uint8_t mask, uint8_t value,
                                                                 uint32_t since_epoch)
{
    owner_cmd_t cmd = { .type = CMD_SET_RELAY_MASK_AUTHORIZED,
                        .off_epoch = since_epoch,
                        .args.set_relay_mask = { .mask = mask, .value = value } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return ESP_ERR_TIMEOUT;
    }
    return r.err;
}

/* ---- Digital IO ---- */

esp_err_t kiln_io_owner_command_set_io(uint8_t index, bool level)
{
    owner_cmd_t cmd = { .type = CMD_SET_IO, .args.set_io = { .index = index, .level = level } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return ESP_ERR_TIMEOUT;
    }
    return r.err;
}

esp_err_t kiln_io_owner_command_set_io_dir(uint8_t index, bool input, bool pullup)
{
    owner_cmd_t cmd = { .type = CMD_SET_IO_DIR,
                        .args.set_io_dir = { .index = index, .input = input, .pullup = pullup } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return ESP_ERR_TIMEOUT;
    }
    return r.err;
}

esp_err_t kiln_io_owner_command_all_relays_off(void)
{
    owner_cmd_t cmd = { .type = CMD_ALL_RELAYS_OFF };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return ESP_ERR_TIMEOUT;
    }
    return r.err;
}

esp_err_t kiln_io_owner_command_read(kiln_io_state_t *out_state)
{
    owner_cmd_t cmd = { .type = CMD_READ };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return ESP_ERR_TIMEOUT;
    }
    if (out_state) {
        *out_state = r.read_state;
    }
    return r.err;
}

/* ---- Raw SX1509 passthrough ---- */

kiln_io_owner_sx_result_t kiln_io_owner_command_sx_write_reg(uint8_t reg, uint8_t value,
                                                              uint32_t *out_safety_sources)
{
    owner_cmd_t cmd = { .type = CMD_SX_WRITE_REG, .args.sx_write_reg = { .reg = reg, .value = value } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return KILN_IO_OWNER_SX_TIMEOUT;
    }
    if (out_safety_sources) {
        *out_safety_sources = r.safety_sources;
    }
    return r.sx_result;
}

esp_err_t kiln_io_owner_command_sx_read_reg(uint8_t reg, uint8_t *out_buf, size_t len)
{
    if (len > sizeof(((owner_result_t *)0)->sx_buf)) {
        return ESP_ERR_INVALID_ARG;
    }
    owner_cmd_t cmd = { .type = CMD_SX_READ_REG, .args.sx_read_reg = { .reg = reg, .len = len } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return ESP_ERR_TIMEOUT;
    }
    if (r.err == ESP_OK && out_buf) {
        memcpy(out_buf, r.sx_buf, r.sx_len);
    }
    return r.err;
}

kiln_io_owner_sx_result_t kiln_io_owner_command_sx_set_dir(uint16_t dir_mask)
{
    owner_cmd_t cmd = { .type = CMD_SX_SET_DIR, .args.sx_mask16 = { .mask = dir_mask } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return KILN_IO_OWNER_SX_TIMEOUT;
    }
    return r.sx_result;
}

kiln_io_owner_sx_result_t kiln_io_owner_command_sx_set_pullup(uint16_t mask)
{
    owner_cmd_t cmd = { .type = CMD_SX_SET_PULLUP, .args.sx_mask16 = { .mask = mask } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return KILN_IO_OWNER_SX_TIMEOUT;
    }
    return r.sx_result;
}

kiln_io_owner_sx_result_t kiln_io_owner_command_sx_set_opendrain(uint16_t mask)
{
    owner_cmd_t cmd = { .type = CMD_SX_SET_OPENDRAIN, .args.sx_mask16 = { .mask = mask } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return KILN_IO_OWNER_SX_TIMEOUT;
    }
    return r.sx_result;
}

esp_err_t kiln_io_owner_command_sx_set_debounce(uint16_t mask, uint8_t config)
{
    owner_cmd_t cmd = { .type = CMD_SX_SET_DEBOUNCE,
                        .args.sx_set_debounce = { .mask = mask, .config = config } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return ESP_ERR_TIMEOUT;
    }
    return r.err;
}

kiln_io_owner_sx_result_t kiln_io_owner_command_sx_set_int_mask(uint16_t mask, uint32_t sense)
{
    owner_cmd_t cmd = { .type = CMD_SX_SET_INT_MASK,
                        .args.sx_set_int_mask = { .mask = mask, .sense = sense } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return KILN_IO_OWNER_SX_TIMEOUT;
    }
    return r.sx_result;
}

kiln_io_owner_sx_result_t kiln_io_owner_command_sx_led_driver(uint8_t pin, bool enable, uint8_t intensity)
{
    owner_cmd_t cmd = { .type = CMD_SX_LED_DRIVER,
                        .args.sx_led_driver = { .pin = pin, .enable = enable, .intensity = intensity } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return KILN_IO_OWNER_SX_TIMEOUT;
    }
    return r.sx_result;
}

esp_err_t kiln_io_owner_command_sx_reset(bool hard)
{
    owner_cmd_t cmd = { .type = CMD_SX_RESET, .args.sx_reset = { .hard = hard } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return ESP_ERR_TIMEOUT;
    }
    return r.err;
}

esp_err_t kiln_io_owner_command_sx_scan(uint8_t *out_found, size_t max_found, size_t *out_count)
{
    if (max_found > sizeof(((owner_result_t *)0)->sx_buf)) {
        max_found = sizeof(((owner_result_t *)0)->sx_buf);
    }
    owner_cmd_t cmd = { .type = CMD_SX_SCAN, .args.sx_scan = { .max_found = max_found } };
    owner_result_t r;
    if (!post_and_wait(&cmd, &r)) {
        return ESP_ERR_TIMEOUT;
    }
    if (r.err == ESP_OK) {
        if (out_found) {
            memcpy(out_found, r.sx_buf, r.sx_len);
        }
        if (out_count) {
            *out_count = r.sx_len;
        }
    }
    return r.err;
}
