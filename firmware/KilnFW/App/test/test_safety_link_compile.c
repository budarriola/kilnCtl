// ROADMAP.md M13's TASK 2: safety_link.c was ~3900 lines of the KilnFW <->
// SaftyFW link -- several of the defects fixed this week (the stashed
// commit-rejection frame, the reply-window race, the trip-event capture
// logic) lived inside it, and until this file, none of it could compile off
// -target: it pulls in driver/gpio.h, driver/uart.h, a dozen kilnlink/*
// codecs, and safety_cfg_store.h. safety_trip_decision.c was pulled OUT of
// this file for exactly that reason (three lines of boolean algebra were
// worth extracting so they could be host-tested); this file does the other
// half of the job the extraction sidestepped -- getting the REST of
// safety_link.c to compile and link off-target at all, following the same
// precedent as ota_http.c (commit da4918c, "Host-test the OTA auth
// decisions") and zones_http.c/profile_executor.c/profiles_http.c before it:
// #include the real .c directly (its own header comment lists which static
// functions have no other seam) rather than restate its logic somewhere
// host-friendly.
//
// Later split into six translation units (safety_link.c/_frames.c/_inbox.c/
// _poll.c/_commands.c/_payload.c -- the owner's 1500-line rule) once
// safety_link.c itself grew to 4183 lines; see safety_link_internal.h's own
// header comment for the seams and which functions' linkage changed. This
// file still proves the exact same thing it always did -- "the driver
// compiles and links off-target, and these two decode functions are pinned"
// -- it just now #includes all six real .c files (in dependency order)
// instead of one, since the functions under test now live in different
// translation units that link together into this same executable.
//
// What this closes: safety_apply_status() -- the Frame A (GET_STATUS) wire
// decode -- had zero host coverage. It has two real decisions worth pinning:
// (1) it accepts EITHER the V1 (23-byte) or V2 (24-byte) status frame, never
// rejecting one in favor of the other (2026-08-23 skew-safety fix, see the
// function's own comment) and (2) SAFETY_FLAG_TEMP_VALID is the sole
// authority for whether tc_temp_c/cj_temp_c are trusted -- a peer that sends
// live-looking floats with the flag clear must still read back as NaN, not
// as a plausible temperature. Also pins safety_link_versions_compatible()'s
// two-sided protocol/min_compatible comparison.
//
// What this does NOT close: the poll task's own scheduling/timing logic
// (safety_poll_task itself, the initial-announce burst cadence, the
// reply-window race class of bug), safety_link_start()'s real hardware
// init path (UART/GPIO), or anything behind safety_exchange()'s blocking
// request/reply cycle -- those either need real time-under-test or a much
// larger fake uart_owner/uart_protocol that actually queues and replies,
// which is future work, not this pass. This file proves the FILE compiles
// and links off-target, and exercises the two static decode functions with
// the clearest "cause matters more than remedy" stakes (a plausible-looking
// fake temperature reading a bad decode could hand an operator).
//
// The ~15 external functions (MAX31856_*/kiln_io_*/thermo_owner_*/
// zones_config_*/safety_cfg_store_*, uart_owner_*/uart_protocol_*) below are
// FAKE bodies -- safety_link.c calls them but this test never reaches those
// call sites (safety_link_start()/safety_poll_task() are never invoked),
// so "compiles and links" is all they need to provide, same convention as
// test_backup_import.c's zones_config_*() fakes.

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "fake_gpio.h" /* fault-hold tests read the physical fault pin level */
#include "fake_sysinfo.h" /* scripted hal_sysinfo_random_u32() for the test-trip request_id seed */
#include "fake_time.h" /* hal_time.h's host fake -- safety_link_inbox.c's safety_exchange() now
                        * calls hal_time_now_us() for link_reply_us (HW_ABSTRACTION.md "Still
                        * open") -- see fake_time.c already linked into this executable's build
                        * command (build_host_tests.ps1) for the safety_cfg_store hal_time
                        * migration, same fake now doubles for this. */

#include "MAX31856.h"
#include "kiln_io.h"
#include "profile_executor.h"
#include "thermo_owner.h"
#include "zones_config_accessors.h"
#include "zones_config_json.h" /* THERMO_MASK_SAFETY_TC */
#include "kilnlink/kilnlink_context.h"
#include "safety_cfg_store.h"
#include "kilnlink/kilnlink_fw_version.h" /* Frame C drift pin: CommonFW codec as reference */
#include "kilnlink/kilnlink_power.h" /* cost-e1: Frame E energy_wh, encoded by the CommonFW codec */

MAX31856Class *MAX31856_bus_channel(MAX31856BusClass *bus, uint8_t channel)
{ (void)bus; (void)channel; return NULL; }
esp_err_t MAX31856_get_config(MAX31856Class *ch, MAX31856Config *out_cfg)
{ (void)ch; (void)out_cfg; return ESP_FAIL; }
esp_err_t MAX31856_read_all(MAX31856BusClass *bus, MAX31856Reading *out, size_t max_readings, size_t *out_count)
{ (void)bus; (void)out; (void)max_readings; (void)out_count; return ESP_FAIL; }
static uint8_t s_stub_relay_shadow = 0;
uint8_t kiln_io_get_relay_shadow(const kiln_io_t *io) { (void)io; return s_stub_relay_shadow; }
uint8_t aux_outputs_cfg_enabled_mask(void) { return 0; } /* WP-9: safety_pico_relay_mask() */
static uint8_t s_stub_step_relay_pub = 0; /* RELAYSTEP M3: relays held ON by profile relay steps */
uint8_t profile_executor_step_relay_pub_mask(void) { return s_stub_step_relay_pub; }
static bool s_stub_zones_active = false; /* WP6b test: report zones active with the own setpoints below */
static float s_stub_own_sp[3] = {0.0f, 0.0f, 0.0f};
static float s_stub_trim[3] = {0.0f, 0.0f, 0.0f};
static float s_stub_target = 1200.0f;          /* S2-COOL test: the shared live target */
static bool s_stub_zone_active[3] = {true, true, true};
static profile_exec_state_t s_stub_exec_state = PROFILE_EXEC_IDLE;
void profile_executor_get_status(profile_exec_status_t *out)
{
    if (out) {
        memset(out, 0, sizeof(*out));
        if (s_stub_zones_active) {
            out->state = s_stub_exec_state;
            out->target_c = s_stub_target; /* the shared target: must NOT be what the link sends per zone */
            for (int i = 0; i < 3; i++) {
                out->zones[i].active = s_stub_zone_active[i];
                out->zones[i].own_setpoint_c = s_stub_own_sp[i];
                out->zones[i].trim_applied_c = s_stub_trim[i];
            }
        }
    }
}
static bool s_stub_cfg_store_has_data = true;
bool safety_cfg_store_has_data(void) { return s_stub_cfg_store_has_data; }
bool safety_cfg_store_maybe_refetch(SafetyLinkClass *link, uint16_t live_config_crc)
{ (void)link; (void)live_config_crc; return false; }
bool safety_cfg_store_refetch(SafetyLinkClass *link, uint16_t config_crc)
{ (void)link; (void)config_crc; return false; }
bool safety_cfg_store_refetch_nonblocking(SafetyLinkClass *link, uint16_t config_crc)
{ (void)link; (void)config_crc; return false; }
static MAX31856Reading s_stub_readings[4];
static size_t s_stub_reading_count = 0;
esp_err_t thermo_owner_command_read_all(MAX31856Reading *out, size_t max_readings, size_t *out_count)
{
    if (s_stub_reading_count == 0) { (void)out; (void)max_readings; (void)out_count; return ESP_FAIL; }
    size_t n = s_stub_reading_count < max_readings ? s_stub_reading_count : max_readings;
    memcpy(out, s_stub_readings, n * sizeof(out[0]));
    *out_count = n;
    return ESP_OK;
}
static uint8_t s_stub_tmask[8];  /* 0 = identity */
static uint8_t s_stub_thermo_count = 3;
static uint8_t s_stub_safety_tc_type = 0;
uint8_t zones_config_get_thermo_count(void) { return s_stub_thermo_count; }
static uint8_t s_stub_rmask[8];  /* 0 = identity */
bool zones_config_get_relay_mask(uint8_t zone_index, uint8_t *out_mask)
{
    if (zone_index >= 8u) return false;
    if (out_mask) *out_mask = s_stub_rmask[zone_index] ? s_stub_rmask[zone_index] : (uint8_t)(1u << zone_index);
    return true;
}
bool zones_config_get_safety_tc_type(uint8_t *out_tc_type) { if (out_tc_type) *out_tc_type = s_stub_safety_tc_type; return true; }
bool zones_config_is_valid(void) { return true; }
static float s_stub_zone_cap[3] = {1300.0f, 1300.0f, 1300.0f}; /* S2-COOL: per-zone ceiling the floor is capped at */
float zones_config_peek_slot_max_temp_c(uint8_t zone_index) { return zone_index < 3 ? s_stub_zone_cap[zone_index] : 0.0f; }
/* AUDIT_THERMOCOUPLE LOW-1: the context frame now resolves each zone through its thermo mask.
 * Identity mask stub (zone i -> channel i); the mask-mean logic itself is covered in
 * test_max31856_hal_spi.c against the real thermo_zone_raw_from_readings(). */
bool zones_config_get_thermo_mask(uint8_t zone_index, uint8_t *out_mask)
{
    if (zone_index >= 8u) return false;
    if (out_mask) *out_mask = s_stub_tmask[zone_index] ? s_stub_tmask[zone_index] : (uint8_t)(1u << zone_index);
    return true;
}
/* F1: mirrors the real thermo_reading_ok(): freshness is AGE, never .stale. */
bool thermo_reading_ok(const MAX31856Reading *r)
{
    if (!r) return false;
    bool too_old = r->continuous && (r->age_ms > MAX31856_CONTROL_MAX_AGE_MS);
    bool fault_bits_bad = (r->fault_status & (0x01u | 0x02u | 0x40u | 0x80u)) != 0;
    if (r->age_ms == MAX31856_READING_AGE_UNKNOWN) too_old = true;
    return !r->spi_failed && !isnan(r->tc_temperature_c) && !fault_bits_bad && !too_old;
}
static float s_stub_j7_c = NAN;
static bool s_stub_j7_ok = false;
float thermo_zone_raw_with_j7(const MAX31856Reading *readings, size_t count, uint8_t thermo_mask, bool *out_valid)
{
    (void)readings; (void)count; (void)thermo_mask;
    if (out_valid) *out_valid = s_stub_j7_ok;
    return s_stub_j7_ok ? s_stub_j7_c : NAN;
}
float thermo_zone_raw_from_readings(const MAX31856Reading *readings, size_t count, uint8_t thermo_mask,
                                    bool *out_valid)
{
    for (size_t r = 0; readings && r < count; r++) {
        if (thermo_mask == (uint8_t)(1u << readings[r].channel)) {
            bool ok = thermo_reading_ok(&readings[r]);
            if (out_valid) *out_valid = ok;
            return ok ? readings[r].tc_temperature_c : NAN;
        }
    }
    if (out_valid) *out_valid = false;
    return NAN;
}

/* 2026-09-10 opus review: safety_link_poll.c (#included below) now calls
 * safety_ceiling_sync_reconcile_on_link_up() on every tick the link is up,
 * to close the "link-down bypass" gap in the Pico-ceiling invariant (see
 * safety_ceiling_sync.h's own comment). The real implementation
 * (safety_ceiling_sync.c) pulls in zones_config_accessors.c's real
 * getters and safety_cfg_http.c's UART exchange machinery -- outside what
 * this executable links (it exists to compile-check safety_link.c's own
 * logic, same "everything else is faked" convention as every other stub on
 * this page). Faked as a no-op; the zones_config_get_safety_tc_type()/
 * zones_config_is_valid() stubs just above now serve only backup_export.c's
 * read-back use of the field (the removed safety_sync_tc_type()'s own use
 * of them is gone) -- this file is not the place ceiling-sync behaviour is
 * tested (that is test_safety_ceiling_policy.c at the pure-logic layer and
 * test_zones_http.c's test_reconcile_on_link_up_*() at the ESP-glue layer). */
void safety_ceiling_sync_reconcile_on_link_up(SafetyLinkClass *link) { (void)link; }
/* 2026-09-22: safety_link_poll.c's tick call site moved to the non-blocking
 * entry point (advisory adopted from the opus review that also fixed the
 * s_reconcile_lock TOCTOU race) -- faked here the same no-op way as the
 * blocking form just above, for the same reason. */
void safety_ceiling_sync_reconcile_on_link_up_nonblocking(SafetyLinkClass *link) { (void)link; }

/* 2026-09-15 (item HIGH1 of review_divergence_wiring_60d6552f_2026-09-15.md):
 * safety_link_poll.c (#included below) now also owns the deferred Pico-half
 * recapture poll that used to live in ui_page_home_refresh.c. That pulls in
 * the persist/ config store and the flash-worker dispatch, neither of which
 * this compile-check executable links -- same "everything else is faked"
 * convention as the stubs above. The poll's real behaviour is not tested
 * here; this file only needs safety_poll_task() to link. */
static bool s_stub_standing_diverged_latched = false;
bool safety_ceiling_sync_is_standing_diverged(char *reason_out, size_t reason_cap)
{
    if (reason_out && reason_cap > 0) { reason_out[0] = 0; }
    return s_stub_standing_diverged_latched;
}
/* 2026-09-16 (HIGH 1 of the adversarial review of 60d6552f): these three
 * stubs are no longer inert. safety_poll_task is the SOLE sender of the
 * ESP->Pico GET_STATUS heartbeat the Pico's S6b LINK_DEAD guard watches, and
 * the recapture service call sits immediately before that send. If the
 * recapture blocks the poll task for longer than link_timeout_s (10.0 s
 * default) the Pico trips S6b and ruins a firing. The stubs below model a
 * SLOW flash job by advancing the fake clock from inside the dispatch --
 * simulating a stuck NVS write rather than waiting on a real one -- so the
 * test at the bottom of this file can measure how much time the poll task
 * itself loses to it. */
static bool s_stub_recapture_pending = false;
static int s_stub_autosave_calls = 0;

/* How long a pathologically slow flash job takes, in fake microseconds.
 * Deliberately longer than the 10.0 s link_timeout_s default and a
 * non-round number (fake_time.h: idealized round steps hide bugs). */
#define STUB_SLOW_FLASH_JOB_US 11987003ull

bool kiln_cfg_store_pico_half_recapture_pending(void) { return s_stub_recapture_pending; }
/* KCFG-STALE: selective refresh owed after an operator-intent commit; serviced by the same job, bypassing the
 * divergence gate. */
static bool s_stub_refresh_owed = false;
static int s_stub_refresh_service_calls = 0;
static bool s_stub_restore_in_flight = false;
static bool s_stub_refresh_failed = false;
bool kiln_cfg_store_pico_half_refresh_owed(void) { return s_stub_refresh_owed; }
bool kiln_cfg_store_pico_half_refresh_due_now(void) { return s_stub_refresh_owed && !s_stub_refresh_failed; }
bool kiln_cfg_store_service_pico_half_refresh(char *reason_out, size_t reason_cap)
{
    if (reason_out && reason_cap > 0) { reason_out[0] = 0; }
    s_stub_refresh_service_calls++;
    s_stub_refresh_owed = false;
    return true;
}
bool backup_import_restore_in_flight(void) { return s_stub_restore_in_flight; }
void *g_stub_autosave_dispatcher = (void *)-1;
bool kiln_cfg_store_autosave_from_live_for_dispatcher(void *dispatcher_task, char *reason_out,
                                                      size_t reason_cap)
{
    if (reason_out && reason_cap > 0) { reason_out[0] = 0; }
    g_stub_autosave_dispatcher = dispatcher_task;
    s_stub_autosave_calls++;
    return true;
}

/* Await-the-job dispatch. The real one ends in xSemaphoreTake(s_bx_done,
 * portMAX_DELAY) -- `timeout_ms` bounds ONLY acquiring the worker, never the
 * job itself (flash_worker.h). So the caller really does pay the whole job
 * duration, which is what advancing the clock here models. */
esp_err_t uart_bridge_ext_run_on_flash_worker_timeout(void (*fn)(void *arg), void *arg,
                                                       uint32_t timeout_ms)
{
    (void)timeout_ms;
    fake_time_advance_us(STUB_SLOW_FLASH_JOB_US);
    if (fn) { fn(arg); }
    return ESP_OK;
}

/* NON-BLOCKING post. Returns immediately; the job is held for the worker to
 * run on one of its own later loop iterations. */
static void (*s_stub_posted_fn)(void *arg) = NULL;
esp_err_t uart_bridge_ext_post_on_flash_worker(void (*fn)(void *arg))
{
    if (!fn) { return ESP_ERR_INVALID_ARG; }
    if (s_stub_posted_fn) { return ESP_ERR_INVALID_STATE; }
    s_stub_posted_fn = fn;
    return ESP_OK;
}

/* Runs whatever is posted the way bx_worker_task would -- on the WORKER's
 * time, not the poster's. The clock advance is inside here precisely to show
 * the cost landed on the worker instead of on safety_poll_task. */
static void stub_run_posted_job_as_the_worker_would(void)
{
    void (*fn)(void *arg) = s_stub_posted_fn;
    s_stub_posted_fn = NULL;
    if (fn) {
        fake_time_advance_us(STUB_SLOW_FLASH_JOB_US);
        fn(NULL);
    }
}

// heat_enable_service_pending_release() -- 2026-09-15 fix
// (docs/audits/profile_executor_coredump_2026-09-15.md): safety_link_poll.c's
// safety_poll_task() now drains a pending heat_enable release once per loop,
// same "cross-module dependency, don't drag in its own state machine"
// convention as the fakes above -- heat_enable.c's own behaviour is tested by
// test_heat_enable.c, not here; this file only needs safety_poll_task() to
// link and call something.
void heat_enable_service_pending_release(void) { /* not exercised by this file's tests */ }

// relay_cycles_note_safety_edge() -- RELAY_LIFE_BUDGET.md.
// safety_apply_status() (safety_link_frames.c) now calls this once per
// OBSERVED K4 (SAFETY_FLAG_RELAY) transition. Faked as a plain counter, same
// "cross-module dependency, don't drag in its own NVS machinery" convention
// as safety_cfg_store_refetch()'s fake just above -- relay_cycles.c's own
// persistence is tested by test_relay_cycles.c, not here; this file only
// needs to prove safety_link_frames.c calls it the right NUMBER of times.
static int s_stub_relay_cycles_safety_edge_calls = 0;
void relay_cycles_note_safety_edge(void) { s_stub_relay_cycles_safety_edge_calls++; }
/* H9 CT alarm service (safety_poll_task calls it each pass); not exercised here. */
void ct_leak_alarm_service(SafetyLinkClass *link) { (void)link; }

esp_err_t uart_owner_init(uart_owner_t *owner, uart_port_t port, int tx_io, int rx_io,
                           int baud_rate, unsigned queue_len, unsigned task_priority,
                           uint32_t stack_depth, int core_id)
{ (void)owner; (void)port; (void)tx_io; (void)rx_io; (void)baud_rate; (void)queue_len;
  (void)task_priority; (void)stack_depth; (void)core_id; return ESP_FAIL; }
esp_err_t uart_owner_deinit(uart_owner_t *owner) { (void)owner; return ESP_OK; }
uint32_t uart_owner_get_rx_error_count(const uart_owner_t *owner) { (void)owner; return 0; }

esp_err_t uart_protocol_init(uart_protocol_t *proto, uart_owner_t *owner,
                              uart_proto_device_t own_device, unsigned task_priority,
                              uint32_t stack_depth, int core_id)
{ (void)proto; (void)owner; (void)own_device; (void)task_priority; (void)stack_depth;
  (void)core_id; return ESP_FAIL; }
esp_err_t uart_protocol_deinit(uart_protocol_t *proto) { (void)proto; return ESP_OK; }
esp_err_t uart_protocol_register_task(uart_protocol_t *proto, uint8_t task_id,
                                       unsigned inbox_len, QueueHandle_t *out_inbox)
{ (void)proto; (void)task_id; (void)inbox_len; if (out_inbox) *out_inbox = NULL; return ESP_FAIL; }
esp_err_t uart_protocol_unregister_task(uart_protocol_t *proto, uint8_t task_id)
{ (void)proto; (void)task_id; return ESP_OK; }
esp_err_t uart_protocol_get_task_broadcast_dropped(uart_protocol_t *proto, uint8_t task_id,
                                                    uint32_t *out)
{ (void)proto; (void)task_id; if (out) *out = 0; return ESP_OK; }
esp_err_t uart_protocol_get_deframe_stats(uart_protocol_t *proto, uint32_t *out_frames_deframed,
                                          uint32_t *out_frames_routed_nowhere,
                                          uint32_t *out_frame_length_mismatch,
                                          uint32_t *out_frame_crc_mismatch,
                                          uint32_t *out_frame_resync)
{ (void)proto;
  if (out_frames_deframed) *out_frames_deframed = 0;
  if (out_frames_routed_nowhere) *out_frames_routed_nowhere = 0;
  if (out_frame_length_mismatch) *out_frame_length_mismatch = 0;
  if (out_frame_crc_mismatch) *out_frame_crc_mismatch = 0;
  if (out_frame_resync) *out_frame_resync = 0;
  return ESP_OK; }
// A small canned queue, controllable per-test, rather than the previous
// always-ESP_ERR_TIMEOUT stub -- needed below to drive safety_drain_inbox_
// ex()'s receive loop directly (its ONE registered consumer of link->inbox,
// per that function's own comment) so the ROLLBACK_RESULT (0x25) stash
// branch can be exercised without needing a real uart_protocol_t/queue.
// Every OTHER test in this file still gets ESP_ERR_TIMEOUT (an empty queue),
// unchanged from before -- see fake_inbox_reset(), called at the top of
// every test that touches this.
#define FAKE_INBOX_CAP 4
static uart_proto_message_t s_fake_inbox[FAKE_INBOX_CAP];
static int s_fake_inbox_count = 0;
static int s_fake_inbox_pos = 0;

// Models a reply that genuinely has not arrived yet at the moment a drain
// call's internal while loop first empties the queue -- e.g. a real
// SAFETY_CMD_PARAM reply still in flight on the wire after an unrelated
// frame (STATUS/DIAG/POWER) was dequeued first and degraded that call's own
// wait to zero (safety_drain_still_waiting(), safety_link.h). When
// s_fake_inbox_auto_push_after_first_timeout is set, the FIRST time this
// stub's queue goes empty it still reports ESP_ERR_TIMEOUT for that call (it
// really wasn't there yet) but then enqueues s_fake_inbox_delayed_msg so a
// LATER call -- the retry a looped safety_drain_inbox() caller makes with
// its own remaining budget -- finds it. Used by
// test_get_param_survives_a_leading_unrelated_frame() to distinguish the
// fixed call-site loop from the old single-call behavior it replaces.
// NOT the same as "armed at test setup": this only goes true once
// uart_protocol_send_broadcast()'s leading-push branch has actually run (see
// below), so the unrelated pre-send stale-stash drain
// (safety_link_get_param()'s own `safety_drain_inbox(link, 0)` before it
// sends anything) never counts as the "first timeout" this models -- only a
// timeout observed AFTER the leading frame was queued does.
static bool s_fake_inbox_auto_push_armed = false;
static bool s_fake_inbox_auto_push_done = false;
static uart_proto_message_t s_fake_inbox_delayed_msg;

// Opt-in only: advances the fake clock on every empty uart_protocol_receive()
// poll. Left OFF by default -- the link_reply_us tests (test_link_reply_us_*
// above) time an exchange by the EXACT number of microseconds their own stub
// advances via s_stub_broadcast_advance_us, and safety_drain_inbox()'s
// internal loop calls this stub again (finding the queue now empty) right
// after consuming the one reply message pushed at send time; advancing the
// clock unconditionally on every empty poll would inflate those exact-match
// timings. Only test_get_param_no_reply_reports_timeout() (a genuine,
// permanently-empty-queue case with no exact timing to pin) needs this on,
// so it explicitly arms it, and every reset function turns it back off.
static bool s_fake_inbox_advance_time_on_empty = false;

// Spin guard: counts consecutive empty uart_protocol_receive() polls. With
// s_fake_inbox_advance_time_on_empty left at its default (off), the fake
// clock never moves, so a call-site loop that re-derives its remaining
// budget from hal_time_now_us() (safety_link_get_param()/safety_link_
// get_stack_margin()) spins forever instead of ever observing
// remaining_ms == 0 -- and build_host_tests.ps1 has no per-executable
// timeout, so that hang would silently hold a build-gate slot rather than
// failing fast. Reset whenever the queue produces a message (by index or by
// push) or on fake_inbox_reset(); once consecutive empty polls pass
// SPIN_GUARD_LIMIT, print one line naming the problem and abort() so the
// hang surfaces as a fast, loud test failure instead.
#define SPIN_GUARD_LIMIT 100000
static uint32_t s_fake_inbox_empty_poll_count = 0;

static void fake_inbox_reset(void)
{
    s_fake_inbox_count = 0;
    s_fake_inbox_pos = 0;
    s_fake_inbox_auto_push_armed = false;
    s_fake_inbox_auto_push_done = false;
    s_fake_inbox_advance_time_on_empty = false;
    s_fake_inbox_empty_poll_count = 0;
}

static void fake_inbox_push(const uart_proto_message_t *msg)
{
    assert(s_fake_inbox_count < FAKE_INBOX_CAP && "grow FAKE_INBOX_CAP");
    s_fake_inbox[s_fake_inbox_count++] = *msg;
    s_fake_inbox_empty_poll_count = 0;
}

/* Poll-loop world (test_linksil_poll_loop_*): when set, the receive below, the broadcast and vTaskDelay() all run on one clock and one modelled Pico. */
static esp_err_t (*s_pl_receive)(uart_proto_message_t *out_msg, uint32_t wait_ms) = NULL;
static void (*s_pl_sent)(const uint8_t *payload, size_t length) = NULL;
static void (*s_pl_delay)(uint32_t ms) = NULL;
esp_err_t uart_protocol_receive(QueueHandle_t inbox, uart_proto_message_t *out_msg, TickType_t wait_ticks)
{
    (void)inbox;
    if (s_pl_receive) return s_pl_receive(out_msg, (uint32_t)wait_ticks);
    if (s_fake_inbox_pos < s_fake_inbox_count) {
        *out_msg = s_fake_inbox[s_fake_inbox_pos++];
        s_fake_inbox_empty_poll_count = 0;
        return ESP_OK;
    }
    if (++s_fake_inbox_empty_poll_count > SPIN_GUARD_LIMIT) {
        fprintf(stderr,
                "uart_protocol_receive stub: queue empty for %u polls with fake clock frozen"
                " -- a no-reply test must set s_fake_inbox_advance_time_on_empty\n",
                (unsigned)s_fake_inbox_empty_poll_count);
        abort();
    }
    if (s_fake_inbox_auto_push_armed && !s_fake_inbox_auto_push_done) {
        s_fake_inbox_auto_push_done = true;
        fake_inbox_push(&s_fake_inbox_delayed_msg);
    }
    /* An empty receive never actually blocked on the fake clock -- without
     * advancing it here, a call-site loop that re-derives its remaining
     * budget from hal_time_now_us() (safety_link_get_param()/safety_link_
     * get_stack_margin()) would spin forever on a genuinely-no-reply case
     * instead of eventually observing remaining_ms == 0. Advance by
     * (roughly) the requested wait plus a small margin so the loop always
     * makes forward progress even when wait_ticks == 0. Opt-in only -- see
     * s_fake_inbox_advance_time_on_empty's own comment above for why this
     * must not run unconditionally. */
    if (s_fake_inbox_advance_time_on_empty) {
        fake_time_advance_us((uint64_t)wait_ticks * portTICK_PERIOD_MS * 1000u + 1000u);
    }
    return ESP_ERR_TIMEOUT;
}
esp_err_t uart_protocol_send(uart_protocol_t *proto, uart_proto_device_t dst_device,
                              uint8_t dst_task, uint8_t src_task, const uint8_t *payload,
                              size_t length, uint32_t ack_timeout_ms)
{ (void)proto; (void)dst_device; (void)dst_task; (void)src_task; (void)payload; (void)length;
  (void)ack_timeout_ms; return ESP_FAIL; }
// Every existing test in this file relies on the always-ESP_FAIL default
// (this file's own top comment: safety_exchange()'s blocking request/reply
// cycle is explicitly out of scope for those) -- so the link_reply_us tests
// below opt IN via this flag rather than changing the default for everyone
// else. Reset to false at the top of every test that touches it, same
// "explicit per-test state, no leftover from a previous test" convention as
// fake_inbox_reset()/s_stub_relay_cycles_safety_edge_calls.
static bool s_stub_broadcast_send_succeeds = false;
// link_reply_us tests drive the fake clock from INSIDE this stub, not the
// test body: safety_exchange() captures reply_start_us immediately before
// this call and reply_stop_us immediately after safety_drain_inbox_for_
// status() returns, with the whole drain (including the fake
// uart_protocol_receive() above) happening synchronously inside THIS
// function call -- there is no other point at which "N us elapsed between
// send and reply" can be injected. When s_stub_broadcast_reply_push is
// true, the stub advances the fake clock by s_stub_broadcast_advance_us and
// enqueues s_stub_broadcast_reply_msg, simulating a real reply landing
// exactly that long after the request was handed to the UART.
static bool s_stub_broadcast_reply_push = false;
static uint64_t s_stub_broadcast_advance_us = 0;
static uart_proto_message_t s_stub_broadcast_reply_msg;
// Enqueued (if set) immediately before s_stub_broadcast_reply_msg, on the
// same send call -- models an unrelated frame (a periodic STATUS/DIAG/POWER
// push) landing in the real inbox ahead of the reply this call actually
// wants. Both land "at send time" from fake_inbox's point of view, same as
// s_stub_broadcast_reply_msg alone always has -- there is no other point in
// this synchronous stub to inject a second, earlier frame. Used by
// test_get_param_survives_a_leading_unrelated_frame() to prove the drain
// loop keeps waiting past it instead of giving up after the first frame.
static bool s_stub_broadcast_leading_push = false;
static uart_proto_message_t s_stub_broadcast_leading_msg;
// Every broadcast payload's first byte (command id), length and a copy of
// the most recent one -- tests assert on what went out, not just that
// something did. Recorded before the success gate so a send that the stub
// then fails is still visible.
#define STUB_BROADCAST_LOG_MAX 8
static unsigned s_stub_broadcast_count = 0;
static uint8_t s_stub_broadcast_cmd[STUB_BROADCAST_LOG_MAX];
static uint8_t s_stub_broadcast_last_payload[128];
static bool s_stub_patch_request_id;
static uint8_t s_stub_request_id_delta;
static size_t s_stub_broadcast_last_len = 0;
esp_err_t uart_protocol_send_broadcast(uart_protocol_t *proto, uart_proto_device_t dst_device,
                                        uint8_t dst_task, uint8_t src_task,
                                        const uint8_t *payload, size_t length)
{ (void)proto; (void)dst_device; (void)dst_task; (void)src_task;
  if (s_pl_sent) { s_pl_sent(payload, length); return ESP_OK; }
  if (s_stub_broadcast_count < STUB_BROADCAST_LOG_MAX) {
      s_stub_broadcast_cmd[s_stub_broadcast_count] = (payload && length) ? payload[0] : 0u;
  }
  s_stub_broadcast_count++;
  s_stub_broadcast_last_len = length;
  if (payload && length <= sizeof(s_stub_broadcast_last_payload)) {
      memcpy(s_stub_broadcast_last_payload, payload, length);
  }
  if (!s_stub_broadcast_send_succeeds) {
      return ESP_FAIL;
  }
  if (s_stub_broadcast_leading_push) {
      fake_inbox_push(&s_stub_broadcast_leading_msg);
      /* Arm the delayed-reply auto-push only from here on -- the leading
       * frame is now genuinely queued, so the NEXT time the fake receive()
       * stub finds the queue empty is the drain call actually racing the
       * real reply, not safety_link_get_param()'s own pre-send stale-stash
       * clear (which runs before this send and must not count). */
      s_fake_inbox_auto_push_armed = true;
  }
  if (s_stub_broadcast_reply_push) {
      if (s_stub_patch_request_id && length == KILNLINK_TEST_TRIP_LEN) {
          /* TEST_TRIP_RESULT reply: byte1 = the request_id just sent (+ delta). */
          s_stub_broadcast_reply_msg.payload[1] = (uint8_t)(payload[2] + s_stub_request_id_delta);
      }
      fake_time_advance_us(s_stub_broadcast_advance_us);
      fake_inbox_push(&s_stub_broadcast_reply_msg);
  }
  return ESP_OK; }

// Same reasoning/precedent as test_ota_http.c and test_safety_cfg_store.c
// (both header-commented at length): stubs/freertos/semphr.h's
// xSemaphoreTake() deliberately always returns pdFALSE on a non-NULL
// handle, which is fine for every OTHER host test (none of them run code
// INSIDE the locked section), but safety_apply_status()'s actual decode
// logic runs inside safety_lock()/safety_unlock() -- a Take that never
// succeeds would make every test below dead-end at "lock failed, frame
// dropped" instead of reaching the code under test. Redirect to a local,
// always-succeeds-on-a-non-NULL-handle replacement for just this file's
// #include of safety_link.c, then restore it immediately after.
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
static inline BaseType_t safety_link_test_xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks)
{
    assert(sem != NULL && "xSemaphoreTake on a NULL handle -- would assert/panic on real FreeRTOS");
    (void)ticks;
    return pdTRUE; // host tests are single-threaded -- a valid handle is always available
}
#define xSemaphoreTake safety_link_test_xSemaphoreTake

// stubs/freertos/task.h's xTaskGetTickCount() is hardcoded to always return 0
// (added purely so profile_executor.c/autotune_engine.c's host tests link --
// see that stub's own header comment). safety_link_frames.c's boot-clear
// retry logic (2026-09-28 fix) needs to observe elapsed time -- the 30 s
// boot-clean window and the inter-attempt retry gap -- so this file needs a
// controllable fake tick count, same "local macro shadow, #undef after this
// #include block" precedent as xSemaphoreTake above. portTICK_PERIOD_MS is
// 1u in the stub (freertos/FreeRTOS.h), so a tick IS a millisecond here.
static TickType_t s_fake_tick_count = 0;
static inline TickType_t safety_link_test_xTaskGetTickCount(void) { return s_fake_tick_count; }
#define xTaskGetTickCount safety_link_test_xTaskGetTickCount
static inline void safety_link_test_vTaskDelay(TickType_t ticks) { if (s_pl_delay) s_pl_delay((uint32_t)ticks); }
#define vTaskDelay safety_link_test_vTaskDelay

/* ESTOPWIRE stand-ins for estop_verification.c (tested on its own): the poll hook only needs these to link. */
static bool s_fake_estop_seen_owed;
static int s_fake_estop_note_calls;
static bool s_fake_estop_note_last_up, s_fake_estop_note_last_pressed;
static int s_fake_estop_write_calls;
static esp_err_t s_fake_estop_write_result = ESP_OK;
void estop_verification_note_input(bool link_up, bool pressed)
{
    s_fake_estop_note_calls++;
    s_fake_estop_note_last_up = link_up;
    s_fake_estop_note_last_pressed = pressed;
    if (link_up && pressed) { s_fake_estop_seen_owed = true; }
}
bool estop_verification_seen_write_owed(void) { return s_fake_estop_seen_owed; }
esp_err_t estop_verification_seen_write(void)
{
    s_fake_estop_write_calls++;
    if (s_fake_estop_write_result == ESP_OK) { s_fake_estop_seen_owed = false; }
    return s_fake_estop_write_result;
}
#include "../drivers/safety/safety_link.c"

// Each of the five files below is its own translation unit in the real
// firmware build, and each independently declares `static const char *TAG
// = "safety_link";` at file scope -- completely unremarkable there (five
// separate TUs, five separate file-scope statics, same convention every
// ESP-IDF source file in this codebase follows). Textually #include-ing
// all of them into this ONE test executable (same "compile the real .c"
// precedent as safety_link.c above) would redefine `TAG` five times in a
// row, which is a hard compile error only because of THIS FILE's unity-
// build strategy -- not a real defect in any of the five. Rather than touch
// five production files to work around a test-only artifact, rename TAG to
// a fresh identifier around each subsequent #include: every ESP_LOGx(TAG,
// ...) call inside the included file still macro-expands to *some* valid,
// distinct `static const char *`, so nothing about those files' own logic
// changes, only which token this test's single merged TU sees for each.
#define TAG TAG_frames
#include "../drivers/safety/safety_link_frames.c"
/* FD-05 link stand-ins: record what safety_apply_trip_event() hands to trip_history_note(). */
static unsigned g_th_note_calls;
static trip_history_entry_t g_th_last_note;
bool trip_history_note(const trip_history_entry_t *e) { g_th_note_calls++; g_th_last_note = *e; return true; }
bool trip_history_note_event(uint32_t pu, uint32_t eu, uint32_t utc, uint32_t bs, float tc, float thr, uint8_t reason, uint8_t seq, uint8_t rep) { (void)rep; trip_history_entry_t e; memset(&e, 0, sizeof(e)); e.pico_uptime_ms = pu; e.esp_uptime_s = eu; e.utc = utc; e.boot_seq = bs; e.safety_tc_c = tc; e.threshold = thr; e.reason = reason; e.pico_trip_seq = seq; e.zone = TRIP_HISTORY_ZONE_UNKNOWN; return trip_history_note(&e); }
unsigned boot_history_recent(boot_history_entry_t out[BOOT_HISTORY_RECENT]) { memset(out, 0, sizeof(boot_history_entry_t) * BOOT_HISTORY_RECENT); out[0].seq = 7u; return 1u; }
void time_sync_get_status(time_sync_status_t *out) { memset(out, 0, sizeof(*out)); }
uint32_t boot_history_latest_seq(void) { return 7u; }
uint8_t boot_history_latest_rep(void) { return 0u; }
uint32_t time_sync_utc_or_zero(void) { return 0u; }
#undef TAG
#define TAG TAG_inbox
#include "../drivers/safety/safety_link_inbox.c"
#undef TAG
#define TAG TAG_poll
#include "../drivers/safety/safety_link_poll.c"
#undef TAG
#define TAG TAG_commands
#include "../drivers/safety/safety_link_commands.c"
#undef TAG
#include "../drivers/safety/safety_link_payload.c" // no TAG of its own -- see that file's header comment

#undef xSemaphoreTake
#undef xTaskGetTickCount
#undef vTaskDelay

// relay_authority.c -- the REAL, compiled chokepoint (not a stub -- no other
// host test in this suite links the real relay_authority_on_blocked(),
// every other caller of it fakes its own body instead, see e.g.
// test_autotune_engine_prestart.c). Included here, alongside the real,
// already-linked safety_link.c above, specifically for ROADMAP.md's
// 2026-09-04 link-loss-heating-block-during-a-Pico-update item: the property
// under test is that safety_link_set_update_in_progress() (which ota_pico_
// relay.c's relay task calls around a Pico update) does NOT relax what
// relay_authority_on_blocked() decides -- and that claim is worthless if
// on_blocked() is a hand-written stand-in rather than the function that
// actually ships. Needs freertos/portmacro.h's portMUX_TYPE/portENTER_
// CRITICAL stand-ins (App/test/stubs/freertos/portmacro.h, added alongside
// this) for its heat-claim spinlock -- host tests are single-threaded, so
// those expand to nothing.
#include "../drivers/owners/relay_authority.c"

// ---------------------------------------------------------------------

static void set_status_frame(uint8_t *p, uint8_t flags, float tc_c, float cj_c,
                              uint8_t tc_fault, float ia, float ib, float ic)
{
    memset(p, 0, SAFETY_LINK_STATUS_FRAME_LEN_V3);
    p[0] = SAFETY_CMD_GET_STATUS;
    p[1] = flags;
    memcpy(&p[2], &tc_c, sizeof(float));
    memcpy(&p[6], &cj_c, sizeof(float));
    p[10] = tc_fault;
    memcpy(&p[11], &ia, sizeof(float));
    memcpy(&p[15], &ib, sizeof(float));
    memcpy(&p[19], &ic, sizeof(float));
}

// Builds a SAFETY_CMD_DIAG (Frame B) payload -- byte layout per
// safety_link_frames.c's safety_apply_diag() header comment. Only the fields
// the boot-clear retry tests care about are parameterized; the rest are
// zeroed (harmless -- safety_apply_diag() doesn't gate on them).
static void set_diag_frame(uint8_t *p, uint8_t trip_reason, uint8_t state)
{
    memset(p, 0, SAFETY_LINK_DIAG_FRAME_LEN_V2);
    p[0] = SAFETY_CMD_DIAG;
    p[1] = trip_reason;
    if (trip_reason >= 1u && trip_reason <= 16u) {
        p[4] = (uint8_t)((1u << (trip_reason - 1u)) & 0xFFu); /* trip_mask LE, as the real Pico sends */
        p[5] = (uint8_t)((1u << (trip_reason - 1u)) >> 8);
    }
    p[24] = state;
}

static SafetyLinkClass make_link(void)
{
    SafetyLinkClass link;
    memset(&link, 0, sizeof(link));
    link.state_lock = xSemaphoreCreateMutex();
    link.xact_lock = xSemaphoreCreateMutex();
    return link;
}

static void test_context_zone_setpoint_is_own_wp6b(void)
{
    TEST_SECTION("WP6b: PUSH_CONTEXT zone setpoint_c is each zone's own setpoint (shared + trim), not the shared target");
    SafetyLinkClass link = make_link();
    link.context_io = (void *)&link;
    link.context_thermo_bus = (void *)&link;
    memset(s_stub_readings, 0, sizeof(s_stub_readings));
    for (int i = 0; i < 3; i++) {
        s_stub_readings[i].channel = (uint8_t)i;
        s_stub_readings[i].tc_temperature_c = 100.0f + (float)i;
    }
    s_stub_reading_count = 3;
    memset(s_stub_tmask, 0, sizeof(s_stub_tmask));
    memset(s_stub_rmask, 0, sizeof(s_stub_rmask));
    s_stub_zones_active = true;
    s_stub_own_sp[0] = 1200.0f;
    s_stub_own_sp[1] = 1225.0f; /* +25 C trim */
    s_stub_own_sp[2] = 1190.0f; /* -10 C trim */
    s_stub_trim[1] = 25.0f;
    s_stub_trim[2] = -10.0f;
    s_stub_broadcast_count = 0;
    safety_build_and_send_context(&link);
    kilnlink_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    TEST_CHECK(kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx) == KILNLINK_CONTEXT_OK,
               "context frame decodes");
    TEST_CHECK(ctx.zones[0].setpoint_c == 1200.0f, "zero-trim zone sends the shared target");
    TEST_CHECK(ctx.zones[1].setpoint_c == 1225.0f, "a +25 C trimmed zone sends its own setpoint (S2 threshold moves by 25)");
    TEST_CHECK(ctx.zones[2].setpoint_c == 1190.0f, "a negative-trim zone sends its own setpoint");
    /* approach-capped cool: commanded setpoint (effective target + trim) below shared + trim: S2 gets the higher */
    s_stub_own_sp[2] = 1170.0f; /* capped effective target 1180 - 10 */
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
    TEST_CHECK(ctx.zones[2].setpoint_c == 1190.0f, "a commanded setpoint below shared + trim sends shared + trim (S2 safe direction)");
    /* capped cool where the effective target is ABOVE the shared target: the commanded setpoint wins */
    s_stub_own_sp[0] = 1250.0f;
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
    TEST_CHECK(ctx.zones[0].setpoint_c == 1250.0f, "a capped zone whose effective target is above the shared target sends its commanded setpoint");
    s_stub_zones_active = false;
    s_stub_trim[1] = s_stub_trim[2] = 0.0f;
}

/* S2-COOL wiring (LOW-3): the frame builder feeds s2_cool_floor from the ACTIVE zones with a valid reading (a J7 zone through the
 * J7 value), sends max(normal, floor) capped per zone at that zone's ceiling (0 = 2500 C fallback), and only to active zones. */
static void s2c_frame(SafetyLinkClass *link, kilnlink_context_t *ctx, float target, float r0, float r1, float r2)
{
    s_stub_readings[0].tc_temperature_c = r0;
    s_stub_readings[1].tc_temperature_c = r1;
    s_stub_readings[2].tc_temperature_c = r2;
    s_stub_target = target;
    for (int i = 0; i < 3; i++) s_stub_own_sp[i] = target;
    safety_build_and_send_context(link);
    memset(ctx, 0, sizeof(*ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, ctx);
}

static void test_context_s2_cool_floor_wiring(void)
{
    TEST_SECTION("S2-COOL: the context frame sends the floor per zone: capped at each zone's ceiling, active zones only, measured-valid only, J7 zone included");
    SafetyLinkClass link = make_link();
    link.context_io = (void *)&link;
    link.context_thermo_bus = (void *)&link;
    memset(s_stub_readings, 0, sizeof(s_stub_readings));
    for (int i = 0; i < 3; i++) s_stub_readings[i].channel = (uint8_t)i;
    s_stub_reading_count = 3;
    memset(s_stub_tmask, 0, sizeof(s_stub_tmask));
    memset(s_stub_rmask, 0, sizeof(s_stub_rmask));
    s_stub_zones_active = true;
    s_stub_exec_state = PROFILE_EXEC_RUNNING;
    s_stub_broadcast_count = 0;
    s2_cool_floor_reset();
    kilnlink_context_t ctx;
    s2c_frame(&link, &ctx, 1200.0f, 1200.0f, 1190.0f, 1195.0f); /* hold: converged, no floor */
    TEST_CHECK(ctx.zones[0].setpoint_c == 1200.0f, "during the hold the setpoint is the plain target");
    s2c_frame(&link, &ctx, 30.0f, 1198.0f, 1190.0f, 1195.0f); /* ramp-0 free cool */
    TEST_CHECK(fabsf(ctx.zones[0].setpoint_c - 1193.0f) < 0.01f, "free cool: zone 0 (hottest, 1198) sends hottest - 5");
    TEST_CHECK(fabsf(ctx.zones[1].setpoint_c - 1193.0f) < 0.01f && fabsf(ctx.zones[2].setpoint_c - 1193.0f) < 0.01f, "every active zone sends the floor");
    /* per-zone cap: zone 2 has a 1000 C ceiling; zone 1 an unset ceiling (0 -> 2500 fallback, so the floor passes uncapped) */
    s_stub_zone_cap[2] = 1000.0f;
    s_stub_zone_cap[1] = 0.0f;
    s2c_frame(&link, &ctx, 30.0f, 1190.0f, 1185.0f, 1180.0f);
    TEST_CHECK(fabsf(ctx.zones[0].setpoint_c - 1185.0f) < 0.01f, "zone 0 sends the floor (1190 - 5)");
    TEST_CHECK(ctx.zones[2].setpoint_c == 1000.0f, "zone 2's floor is capped at its own ceiling");
    TEST_CHECK(fabsf(ctx.zones[1].setpoint_c - 1185.0f) < 0.01f, "a ceiling of 0 falls back to 2500 C: the floor is sent");
    s_stub_zone_cap[1] = s_stub_zone_cap[2] = 1300.0f;
    /* an inactive zone gets no setpoint and does not feed the floor */
    s_stub_zone_active[1] = false;
    s2c_frame(&link, &ctx, 30.0f, 1180.0f, 1500.0f, 1170.0f);
    TEST_CHECK(isnan(ctx.zones[1].setpoint_c), "an inactive zone still sends no setpoint");
    TEST_CHECK(fabsf(ctx.zones[0].setpoint_c - 1180.0f) < 0.01f, "an inactive zone's 1500 C reading is not fed (no rise-drop, floor from the active zones' minima)");
    s_stub_zone_active[1] = true;
    /* a stale/invalid reading is not noted: zone 0 fault bits make it not ok */
    s_stub_readings[0].fault_status = 0x01u;
    s2c_frame(&link, &ctx, 30.0f, 1900.0f, 1170.0f, 1160.0f);
    TEST_CHECK(ctx.zones[1].setpoint_c > 1100.0f && ctx.zones[1].setpoint_c < 1200.0f, "an invalid reading (fault bit) is not fed to the floor");
    s_stub_readings[0].fault_status = 0;
    /* J7 zone (zone 1) is included through the J7 value */
    s2_cool_floor_reset();
    s_stub_tmask[1] = THERMO_MASK_SAFETY_TC;
    s_stub_j7_c = 1210.0f;
    s_stub_j7_ok = true;
    s2c_frame(&link, &ctx, 1200.0f, 1000.0f, 0.0f, 1000.0f); /* converged: reference frame */
    s_stub_j7_c = 1209.0f;
    s2c_frame(&link, &ctx, 30.0f, 1000.0f, 0.0f, 1000.0f);
    TEST_CHECK(fabsf(ctx.zones[0].setpoint_c - 1204.0f) < 0.01f, "the J7 zone value (1209) is the hottest and sets the floor");
    s_stub_j7_ok = false;
    s_stub_tmask[1] = 0;
    s_stub_exec_state = PROFILE_EXEC_IDLE;
    s_stub_target = 1200.0f;
    s_stub_zones_active = false;
    s2_cool_floor_reset();
}

static void test_context_zone_blocks_a4_b4(void)
{
    TEST_SECTION("A4/B4: PUSH_CONTEXT zone blocks -- J7 zone has no measurement and SOURCE_SAFETY_TC; "
                 "tc_fault/sample_counter follow the zone's own mask; RELAY_ON follows the Pico-visible relay mask");
    SafetyLinkClass link = make_link();
    link.context_io = (void *)&link;          /* any non-NULL; stubs ignore it */
    link.context_thermo_bus = (void *)&link;
    memset(s_stub_readings, 0, sizeof(s_stub_readings));
    for (int i = 0; i < 3; i++) {
        s_stub_readings[i].channel = (uint8_t)i;
        s_stub_readings[i].tc_temperature_c = 100.0f + (float)i;
        s_stub_readings[i].fault_status = (uint8_t)((i == 2) ? 0x08u : (0x10u << i)); /* never 0x43: those make thermo_reading_ok false */
        s_stub_readings[i].conv_count = (uint8_t)(0x40u + i); /* j7ride */
        s_stub_readings[i].stale = false;
    }
    s_stub_reading_count = 3;
    s_stub_tmask[0] = 0x04u;                  /* zone 0 reads channel 2 */
    s_stub_tmask[1] = THERMO_MASK_SAFETY_TC;  /* zone 1 = J7 */
    s_stub_rmask[0] = 0x06u;                  /* zone 0 owns relays 2 and 3 */
    s_stub_rmask[1] = 0x01u;
    s_stub_relay_shadow = 0x04u;              /* relay 3 on only */

    s_stub_broadcast_count = 0;
    safety_build_and_send_context(&link);
    kilnlink_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    TEST_CHECK(s_stub_broadcast_count == 1 && kilnlink_context_decode(s_stub_broadcast_last_payload,
               s_stub_broadcast_last_len, &ctx) == KILNLINK_CONTEXT_OK, "context frame encodes and decodes");
    TEST_CHECK(ctx.zone_count >= 2, "context carries zones");
    const kilnlink_zone_context_t *z0 = &ctx.zones[0], *z1 = &ctx.zones[1];
    TEST_CHECK(z0->tc_fault == 0x08u, "zone 0 tc_fault comes from channel 2 (its thermo_mask), not channel 0");
    TEST_CHECK((z0->flags & KILNLINK_ZONE_FLAG_MEASURED_VALID) && z0->measured_c == 102.0f,
               "zone 0 measured from channel 2");
    TEST_CHECK(link.context_sample_counter[0] >= 1u && z0->sample_counter >= 1u,
               "zone 0 sample counter is per ZONE and advances when its mask channel (2) is fresh");
    TEST_CHECK(z0->flags & KILNLINK_ZONE_FLAG_RELAY_ON,
               "zone 0 RELAY_ON from relay_mask & Pico relay mask although executor flag is clear");
    TEST_CHECK(!(z1->flags & KILNLINK_ZONE_FLAG_RELAY_ON), "zone 1 relay 1 off -> RELAY_ON clear");
    TEST_CHECK(z1->flags & KILNLINK_ZONE_FLAG_SOURCE_SAFETY_TC, "J7 zone sets SOURCE_SAFETY_TC");
    TEST_CHECK(!(z1->flags & KILNLINK_ZONE_FLAG_MEASURED_VALID), "J7 zone MEASURED_VALID clear");
    TEST_CHECK(isnan(z1->measured_c), "J7 zone measured_c NaN");
    TEST_CHECK(z1->tc_fault == 0u, "J7 zone tc_fault 0");
    TEST_CHECK(z1->sample_counter == 0u && link.context_sample_counter[1] == 0u, "J7 zone sample counter frozen");
    TEST_CHECK(z1->conv_counter == 0u, "j7ride: a J7 zone carries conv_counter 0");
    TEST_CHECK(z0->conv_counter == 0x42u, "j7ride: a thermocouple zone carries its channel's true conversion counter (channel 2)");

    memset(s_stub_tmask, 0, sizeof(s_stub_tmask));
    memset(s_stub_rmask, 0, sizeof(s_stub_rmask));
    s_stub_reading_count = 0;
    s_stub_relay_shadow = 0;
}

static void test_context_step_relay_not_reported(void)
{
    TEST_SECTION("RELAYSTEP M3: a relay held ON by a profile relay step is not in the relay mask sent to the Pico; a heater relay is");
    SafetyLinkClass link = make_link();
    link.context_io = (void *)&link;
    link.context_thermo_bus = (void *)&link;
    s_stub_relay_shadow = 0x0Cu;     /* relay 3 (heater) and relay 4 (vent step) on */
    s_stub_step_relay_pub = 0x08u;
    s_stub_broadcast_count = 0;
    safety_build_and_send_context(&link);
    kilnlink_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    TEST_CHECK(s_stub_broadcast_count == 1 && kilnlink_context_decode(s_stub_broadcast_last_payload,
               s_stub_broadcast_last_len, &ctx) == KILNLINK_CONTEXT_OK, "M3: context frame decodes");
    TEST_CHECK(ctx.relay_now_mask == 0x04u, "M3: the step relay is stripped, the heater relay stays");
    TEST_CHECK((ctx.relay_recent_mask & 0x08u) == 0u, "M3: the step relay never enters the recent mask");
    s_stub_step_relay_pub = 0;
    s_stub_relay_shadow = 0;
}

static void test_context_zone_blocks_review_lows(void)
{
    TEST_SECTION("review LOW-1..5: beyond-thermo_count zones carry no mask, multi-bit fault OR / freshness, first-bit fallback, "
                 "J7 constant counter and safety tc_type, no-bus zone entries");
    SafetyLinkClass link = make_link();
    link.context_io = (void *)&link;
    link.context_thermo_bus = (void *)&link;
    memset(s_stub_readings, 0, sizeof(s_stub_readings));
    for (int i = 0; i < 3; i++) {
        s_stub_readings[i].channel = (uint8_t)i;
        s_stub_readings[i].tc_temperature_c = 100.0f + (float)i;
    }
    s_stub_reading_count = 3;
    kilnlink_context_t ctx;

    /* LOW-2: 2-zone kiln, relay 3 in zone 0 mask; zone 2 (beyond thermo_count) must not get RELAY_ON. */
    s_stub_thermo_count = 2;
    s_stub_rmask[0] = 0x05u; /* relays 1 and 3 */
    s_stub_rmask[1] = 0x02u;
    s_stub_relay_shadow = 0x04u; /* relay 3 on */
    s_stub_broadcast_count = 0;
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    TEST_CHECK(kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx) == KILNLINK_CONTEXT_OK,
               "LOW-2: frame decodes");
    TEST_CHECK((ctx.zones[0].flags & KILNLINK_ZONE_FLAG_RELAY_ON) != 0u, "LOW-2: zone 0 owns relay 3 -> RELAY_ON");
    TEST_CHECK(!(ctx.zones[2].flags & KILNLINK_ZONE_FLAG_RELAY_ON), "LOW-2: zone 2 beyond thermo_count never RELAY_ON");
    TEST_CHECK(!(ctx.zones[2].flags & KILNLINK_ZONE_FLAG_MEASURED_VALID) && ctx.zones[2].tc_fault == 0u,
               "LOW-2: zone 2 has no channel (no measurement, no fault)");

    /* LOW-3: multi-bit mask 0x03: tc_fault ORs both channels; counter advances only when BOTH are fresh. */
    s_stub_thermo_count = 3;
    memset(s_stub_rmask, 0, sizeof(s_stub_rmask));
    s_stub_relay_shadow = 0;
    s_stub_tmask[0] = 0x03u;
    s_stub_tmask[1] = 0x04u;
    s_stub_readings[0].fault_status = 0x10u;
    s_stub_readings[1].fault_status = 0x20u;
    memset(link.context_sample_counter, 0, sizeof(link.context_sample_counter));
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
    TEST_CHECK(ctx.zones[0].tc_fault == 0x30u, "LOW-3: tc_fault is the OR over every channel in the mask");
    TEST_CHECK(ctx.zones[0].sample_counter == 1u, "LOW-3: both channels fresh -> counter advances");
    s_stub_readings[1].continuous = true;
    s_stub_readings[1].age_ms = MAX31856_CONTROL_MAX_AGE_MS + 1u;
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
    TEST_CHECK(ctx.zones[0].sample_counter == 1u, "LOW-3: one age-expired channel in the mask -> counter holds");
    s_stub_readings[1].age_ms = 0u;
    /* F1: a .stale flag (no new conversion for this reader) with a fresh age keeps the counter advancing. */
    s_stub_readings[1].stale = true;
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
    TEST_CHECK(ctx.zones[0].sample_counter == 2u, "F1: stale-flagged but age-fresh channel -> counter advances");
    s_stub_readings[1].stale = false;
    link.context_sample_counter[0] = 1u;
    /* LOW: MEASURED_VALID follows the counter's freshness rule (single-channel mask: the stub resolves it). */
    s_stub_tmask[0] = 0x01u;
    s_stub_readings[0].continuous = true;
    s_stub_readings[0].age_ms = MAX31856_CONTROL_MAX_AGE_MS + 1u;
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
    TEST_CHECK(!(ctx.zones[0].flags & KILNLINK_ZONE_FLAG_MEASURED_VALID), "LOW: an age-expired channel -> MEASURED_VALID clear");
    s_stub_readings[0].age_ms = 0u;
    s_stub_readings[0].stale = true;
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
    TEST_CHECK((ctx.zones[0].flags & KILNLINK_ZONE_FLAG_MEASURED_VALID) && ctx.zones[0].measured_c == 100.0f,
               "F1: stale-flagged but age-fresh channel keeps MEASURED_VALID and the measured value");
    s_stub_readings[0].stale = false;
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
    TEST_CHECK(ctx.zones[0].flags & KILNLINK_ZONE_FLAG_MEASURED_VALID, "LOW control: fresh channel -> MEASURED_VALID");
    /* ZR-04: fault 0x01 (OPEN) is not ok in the real thermo_reading_ok -> no MEASURED_VALID. */
    s_stub_readings[0].fault_status = 0x01u;
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
    TEST_CHECK(!(ctx.zones[0].flags & KILNLINK_ZONE_FLAG_MEASURED_VALID), "ZR-04: OPEN fault -> MEASURED_VALID clear");
    s_stub_readings[0].fault_status = 0u;
    /* ZR-05: a non-continuous channel is fresh only when !stale. */
    s_stub_readings[0].continuous = false;
    s_stub_readings[0].stale = true;
    {
        uint8_t before = link.context_sample_counter[0];
        safety_build_and_send_context(&link);
        memset(&ctx, 0, sizeof(ctx));
        (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
        TEST_CHECK(!(ctx.zones[0].flags & KILNLINK_ZONE_FLAG_MEASURED_VALID), "ZR-05: stale one-shot -> MEASURED_VALID clear");
        TEST_CHECK(link.context_sample_counter[0] == before, "ZR-05: stale one-shot -> counter holds");
    }
    s_stub_readings[0].stale = false;
    {
        uint8_t before = link.context_sample_counter[0];
        safety_build_and_send_context(&link);
        memset(&ctx, 0, sizeof(ctx));
        (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
        TEST_CHECK(ctx.zones[0].flags & KILNLINK_ZONE_FLAG_MEASURED_VALID, "ZR-05: non-stale one-shot -> MEASURED_VALID");
        TEST_CHECK(link.context_sample_counter[0] == (uint8_t)(before + 1u), "ZR-05: non-stale one-shot -> counter advances");
    }
    /* ZR-11: mask 0x03, channel 0 continuous and fresh, channel 1 a stale one-shot: the zone stays valid with
     * the mean of channel 0 only, and the counter holds (not every mask channel is ok). */
    s_stub_tmask[0] = 0x03u;
    s_stub_readings[0].continuous = true;
    s_stub_readings[0].stale = false;
    s_stub_readings[1].continuous = false;
    s_stub_readings[1].stale = true;
    {
        uint8_t before = link.context_sample_counter[0];
        safety_build_and_send_context(&link);
        memset(&ctx, 0, sizeof(ctx));
        (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
        TEST_CHECK((ctx.zones[0].flags & KILNLINK_ZONE_FLAG_MEASURED_VALID) && ctx.zones[0].measured_c == 100.0f,
                   "ZR-11: stale one-shot sibling -> zone valid, mean from channel 0 only");
        TEST_CHECK(link.context_sample_counter[0] == before, "ZR-11: stale one-shot sibling -> counter holds");
    }
    s_stub_readings[1].stale = false;
    {
        safety_build_and_send_context(&link);
        memset(&ctx, 0, sizeof(ctx));
        (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
        TEST_CHECK(ctx.zones[0].measured_c == 100.5f, "ZR-11: both ok -> mean of both channels");
    }
    s_stub_readings[0].continuous = false;
    s_stub_readings[1].continuous = false;

    link.context_sample_counter[0] = 1u; /* back to the value the LOW-3 checks above left */
    /* LOW-4: mask 0x06 where channel 1 has no reading: the channel that does have one supplies the fault. */
    s_stub_tmask[0] = 0x06u;
    s_stub_tmask[1] = 0x01u;
    s_stub_readings[1].channel = 7u; /* no reading for channel 1 */
    s_stub_readings[0].fault_status = 0u;
    s_stub_readings[2].fault_status = 0x08u;
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
    TEST_CHECK(ctx.zones[0].tc_fault == 0x08u, "LOW-4: the channel that has a reading supplies the fault");
    TEST_CHECK(ctx.zones[0].sample_counter == 1u, "LOW-3: a mask channel with no reading is not fresh -> counter holds");
    s_stub_readings[1].channel = 1u;

    /* LOW-5: J7 on zone 1 while channel 1 is read by zone 0: constant counter 0, safety tc_type. */
    s_stub_tmask[0] = 0x02u;
    s_stub_tmask[1] = THERMO_MASK_SAFETY_TC;
    s_stub_safety_tc_type = 4u;
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
    TEST_CHECK(ctx.zones[1].sample_counter == 0u && (ctx.zones[1].flags & KILNLINK_ZONE_FLAG_SOURCE_SAFETY_TC),
               "LOW-5: J7 counter is constant even though another zone uses channel 1");
    TEST_CHECK(ctx.zones[1].tc_type == 4u, "LOW-5: J7 entry carries the safety tc_type");

    /* LOW-1: no thermo bus -> the configured zones are still sent, MEASURED_VALID clear, RELAY_ON kept. */
    link.context_thermo_bus = NULL;
    s_stub_thermo_count = 2;
    s_stub_tmask[0] = 0x01u;
    s_stub_tmask[1] = 0x02u;
    s_stub_rmask[0] = 0x04u;
    s_stub_rmask[1] = 0x02u;
    s_stub_relay_shadow = 0x04u;
    safety_build_and_send_context(&link);
    memset(&ctx, 0, sizeof(ctx));
    (void)kilnlink_context_decode(s_stub_broadcast_last_payload, s_stub_broadcast_last_len, &ctx);
    TEST_CHECK(ctx.zone_count == 2u, "LOW-1: no bus -> the configured zones (2) are sent, not zero");
    TEST_CHECK(!(ctx.zones[0].flags & KILNLINK_ZONE_FLAG_MEASURED_VALID), "LOW-1: MEASURED_VALID clear without a bus");
    TEST_CHECK((ctx.zones[0].flags & KILNLINK_ZONE_FLAG_RELAY_ON) != 0u, "LOW-1: per-zone RELAY_ON still sent");

    memset(s_stub_tmask, 0, sizeof(s_stub_tmask));
    memset(s_stub_rmask, 0, sizeof(s_stub_rmask));
    s_stub_reading_count = 0;
    s_stub_relay_shadow = 0;
    s_stub_thermo_count = 3;
    s_stub_safety_tc_type = 0;
}

static void test_apply_status_accepts_v1_and_v2_lengths(void)
{
    TEST_SECTION("safety_apply_status -- V1 (23B) and V2 (24B) frames BOTH decode "
                 "(2026-08-23 skew-safety fix: rejecting either would silence Frame A "
                 "whenever one side of the link is on the other frame version)");

    SafetyLinkClass link = make_link();
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */

    set_status_frame(msg.payload, (uint8_t)(SAFETY_FLAG_TEMP_VALID), 123.5f, 24.0f, 0, 1.0f, 2.0f, 3.0f);
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V1 (23-byte) frame is accepted");
    TEST_CHECK(link.cached.tx_dropped_known == false, "V1 frame leaves tx_dropped_known false (no byte 23 to read)");

    msg.payload[23] = 7;
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V2;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V2 (24-byte) frame is accepted");
    TEST_CHECK(link.cached.tx_dropped_known == true, "V2 frame sets tx_dropped_known true");
    TEST_CHECK(link.cached.tx_dropped_sat == 7, "V2 frame's byte 23 becomes tx_dropped_sat");

    // Re-assert V1 AFTER the V2 frame: safety_link.c's own comment says a
    // peer that regresses from V2 to V1 mid-session must not leave a stale
    // "known" flag set. cached.tx_dropped_known is already true from the V2
    // frame above, so this only proves the else-branch fires if it is
    // actually observed flipping back to false here.
    set_status_frame(msg.payload, (uint8_t)(SAFETY_FLAG_TEMP_VALID), 123.5f, 24.0f, 0, 1.0f, 2.0f, 3.0f);
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V1 frame after a V2 frame is still accepted");
    TEST_CHECK(link.cached.tx_dropped_known == false,
               "a peer regressing from V2 to V1 mid-session clears the stale tx_dropped_known flag");

    msg.length = 22;
    link.stats.frame_errors = 0;
    TEST_CHECK(safety_apply_status(&link, &msg) == false, "a length that is neither V1, V2, nor V3 is rejected");
    TEST_CHECK(link.stats.frame_errors == 1, "the rejection is counted as a frame error");
}

// 2026-09-06, CURRENT_SENSE.md sec 4's "Tooling gap": SAFETY_CMD_POWER
// (Frame E) grew a 61-byte V2 layout carrying counts_avg[3] (raw ADC counts,
// independent of calibration) -- same "accept both fixed lengths, gate the
// new field on an explicit flag rather than length alone" shape as Frame A's
// own V1/V2 test just above. Fills the payload by hand (not via kilnlink_
// power_encode(), which this test file has no link to -- CommonFW's codec
// and KilnFW's hand-parser are deliberately two independent implementations
// of the same wire contract, per safety_link.h's own "mirrored here" notes)
// so this test genuinely exercises safety_apply_power()'s own byte offsets
// rather than round-tripping through the same code twice.
static void set_power_frame_v2(uint8_t *p, uint8_t flags, uint16_t c0, uint16_t c1, uint16_t c2)
{
    memset(p, 0, SAFETY_LINK_POWER_FRAME_LEN_V2);
    p[0] = SAFETY_CMD_POWER;
    p[1] = 120; // power_window_s
    p[2] = flags;
    float mains_v = 240.0f;
    memcpy(&p[3], &mains_v, sizeof(float));
    // bytes 7..42 (i_conducting_a/conduction_fraction/p_avg_w per channel)
    // deliberately left zeroed -- not under test here.
    float p_total = 100.0f;
    memcpy(&p[43], &p_total, sizeof(float));
    double energy = 1.0;
    memcpy(&p[47], &energy, sizeof(double));
    memcpy(&p[55], &c0, sizeof(uint16_t));
    memcpy(&p[57], &c1, sizeof(uint16_t));
    memcpy(&p[59], &c2, sizeof(uint16_t));
}

// cost-e1: the Frame E energy counter is cached and served by safety_link_get_power_energy_ex(). The frame is produced by the CommonFW
// ENCODER (the reference layout), so a drift in either side's byte offset or flag bit turns this red. The flags go through the codec
// (pw.flags -> wire -> safety_apply_power), never by setting cached fields.
static void power_energy_apply_flags(SafetyLinkClass *link, double energy_wh, float p_total_w, uint8_t flags)
{
    kilnlink_power_t pw;
    memset(&pw, 0, sizeof(pw));
    pw.power_window_s = 120;
    pw.flags = flags;
    pw.mains_voltage_v = 240.0f;
    pw.p_total_w = p_total_w;
    pw.energy_wh = energy_wh;
    uint8_t wire[KILNLINK_POWER_LEN_V2];
    kilnlink_power_status_t st = KILNLINK_POWER_ERR_BUFFER_TOO_SMALL;
    size_t len = kilnlink_power_encode(&pw, wire, sizeof(wire), &st);
    TEST_CHECK(len == KILNLINK_POWER_LEN_V2 && st == KILNLINK_POWER_OK, "codec encodes a Frame E");
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    memcpy(msg.payload, wire, len);
    msg.length = (uint8_t)len;
    msg.rx_ms = uart_proto_rx_stamp_ms(s_fake_tick_count);
    TEST_CHECK(safety_apply_power(link, &msg) == true, "the encoded Frame E is accepted");
    link->ever_received = true;
    link->cached_tick = s_fake_tick_count;
}

static void power_energy_apply(SafetyLinkClass *link, double energy_wh, float p_total_w)
{
    power_energy_apply_flags(link, energy_wh, p_total_w, 0u);
}

static void test_power_energy_cached_and_gated_on_link_and_freshness(void)
{
    TEST_SECTION("cost-e1: Frame E energy_wh round-trips from an encoded frame; invalid when the link is down or the frame is stale");
    SafetyLinkClass link = make_link();
    link.initialized = true;
    safety_link_power_energy_t pe;
    TEST_CHECK(safety_link_get_power_energy_ex(&link, &pe) == ESP_OK && !pe.valid && pe.energy_wh == 0.0, "no frame yet: invalid, energy 0");

    power_energy_apply(&link, 1234.5678, 900.0f);
    TEST_CHECK(safety_link_get_power_energy_ex(&link, &pe) == ESP_OK, "getter ok");
    TEST_CHECK(pe.valid && pe.energy_wh == 1234.5678 && pe.power_total_w == 900.0f, "fresh frame, link up: energy and total power round-trip exactly");

    power_energy_apply(&link, 0.0, NAN);
    (void)safety_link_get_power_energy_ex(&link, &pe);
    TEST_CHECK(pe.valid && pe.energy_wh == 0.0 && isnan(pe.power_total_w), "a zero counter is valid (non-negative); NaN power is passed through for the caller to judge");

    power_energy_apply(&link, -5.0, 100.0f);
    (void)safety_link_get_power_energy_ex(&link, &pe);
    TEST_CHECK(!pe.valid && pe.energy_wh == 0.0, "a negative counter is invalid");

    power_energy_apply(&link, (double)NAN, 100.0f);
    (void)safety_link_get_power_energy_ex(&link, &pe);
    TEST_CHECK(!pe.valid, "a NaN counter is invalid");

    power_energy_apply(&link, 50.0, 100.0f);
    (void)safety_link_get_power_energy_ex(&link, &pe);
    TEST_CHECK(pe.valid && pe.energy_wh == 50.0, "valid again after a good frame");
    {
        /* review H2 / LOW-5: the flag bits decoded through the real codec, each separately */
        power_energy_apply_flags(&link, 50.0, 100.0f, KILNLINK_POWER_FLAG_CALIBRATED | KILNLINK_POWER_FLAG_MAINS_VOLTAGE_CONFIGURED);
        TEST_CHECK(safety_link_get_power_energy_ex(&link, &pe) == ESP_OK && pe.valid && pe.energy_wh == 50.0 && pe.calibrated && pe.mains_configured && !pe.clipped,
                   "codec flags CALIBRATED + MAINS_CONFIGURED: both set, clipped clear");
        power_energy_apply_flags(&link, 50.0, 100.0f, KILNLINK_POWER_FLAG_MAINS_VOLTAGE_CONFIGURED | KILNLINK_POWER_FLAG_ANY_CHANNEL_CLIPPED);
        (void)safety_link_get_power_energy_ex(&link, &pe);
        TEST_CHECK(pe.valid && !pe.calibrated && pe.mains_configured && pe.clipped, "codec flags MAINS + CLIPPED: calibrated clear");
        power_energy_apply_flags(&link, 50.0, 100.0f, KILNLINK_POWER_FLAG_CALIBRATED);
        (void)safety_link_get_power_energy_ex(&link, &pe);
        TEST_CHECK(pe.valid && pe.calibrated && !pe.mains_configured && !pe.clipped, "codec flag CALIBRATED alone: mains-configured clear");
        power_energy_apply_flags(&link, 50.0, 100.0f, 0u);
        (void)safety_link_get_power_energy_ex(&link, &pe);
        TEST_CHECK(pe.valid && !pe.calibrated && !pe.mains_configured && !pe.clipped, "no flags on the wire: all clear");
        power_energy_apply_flags(&link, 50.0, 100.0f, KILNLINK_POWER_FLAG_CALIBRATED);
        link.ever_received = false;
        (void)safety_link_get_power_energy_ex(&link, &pe);
        TEST_CHECK(!pe.valid && !pe.calibrated && !pe.mains_configured && !pe.clipped, "link down: every flag false");
        link.ever_received = true;
        TEST_CHECK(safety_link_get_power_energy_ex(NULL, &pe) == ESP_ERR_INVALID_ARG, "extended getter: null link refused");
    }

    /* stale frame, link still up: the link's own status frame keeps arriving, the POWER frame does not */
    power_energy_apply(&link, 50.0, 100.0f);
    const uint32_t t0 = uart_proto_rx_stamp_ms(s_fake_tick_count);
    while ((uint32_t)(uart_proto_rx_stamp_ms(s_fake_tick_count) - t0) < SAFETY_LINK_POWER_FRESH_MS + 500u) {
        s_fake_tick_count += 10;
    }
    link.cached_tick = s_fake_tick_count; /* link up (a status frame just arrived) */
    (void)safety_link_get_power_energy_ex(&link, &pe);
    TEST_CHECK(!pe.valid && pe.energy_wh == 0.0, "frame older than SAFETY_LINK_POWER_FRESH_MS with the link up: invalid");

    /* link down, frame fresh: a long silence on the status frames */
    power_energy_apply(&link, 60.0, 100.0f);
    link.ever_received = false; /* a link that never received a status frame is down */
    (void)safety_link_get_power_energy_ex(&link, &pe);
    TEST_CHECK(!pe.valid, "link down: invalid even though a POWER frame is cached");
}

static void test_apply_power_accepts_v1_and_v2_lengths_and_gates_counts_on_flag(void)
{
    TEST_SECTION("safety_apply_power -- V1 (55B, legacy) and V2 (61B, current) frames BOTH "
                 "decode; counts_avg is gated on COUNTS_VALID (bit3), never on length alone "
                 "(CommonFW/docs/LINK_PROTOCOL.md Frame E, 2026-09-06)");

    SafetyLinkClass link = make_link();
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */

    // V1 (55-byte) frame from a legacy Pico: no bytes 55..60 exist at all.
    // power_calibrated bit set, COUNTS_VALID bit clear (a real legacy peer
    // never sets a bit for a field it has never heard of).
    set_power_frame_v2(msg.payload, SAFETY_LINK_POWER_FLAG_CALIBRATED, 0, 0, 0);
    msg.length = SAFETY_LINK_POWER_FRAME_LEN_V1;
    TEST_CHECK(safety_apply_power(&link, &msg) == true, "V1 (55-byte) frame is accepted");
    TEST_CHECK(link.cached.power_counts_valid == false, "V1 frame leaves power_counts_valid false");
    TEST_CHECK(link.cached.power_channel_counts_avg[0] == 0 &&
               link.cached.power_channel_counts_avg[1] == 0 &&
               link.cached.power_channel_counts_avg[2] == 0,
               "V1 frame leaves counts_avg zeroed (nothing on the wire to read)");

    // V2 (61-byte) frame, COUNTS_VALID set, real nonzero counts.
    set_power_frame_v2(msg.payload,
                        (uint8_t)(SAFETY_LINK_POWER_FLAG_CALIBRATED | SAFETY_LINK_POWER_FLAG_COUNTS_VALID),
                        10, 2000, 4095);
    msg.length = SAFETY_LINK_POWER_FRAME_LEN_V2;
    TEST_CHECK(safety_apply_power(&link, &msg) == true, "V2 (61-byte) frame is accepted");
    TEST_CHECK(link.cached.power_counts_valid == true, "V2 frame with the flag set sets power_counts_valid true");
    TEST_CHECK(link.cached.power_channel_counts_avg[0] == 10 &&
               link.cached.power_channel_counts_avg[1] == 2000 &&
               link.cached.power_channel_counts_avg[2] == 4095,
               "V2 frame's counts_avg bytes decode correctly, per channel");

    // NEGATIVE case proving the flag governs, not length: a 61-byte frame
    // with real-looking nonzero bytes at the counts offset but the flag
    // CLEAR must still read back as invalid/zeroed -- exactly the untrusted-
    // wire-input discipline kilnlink_power_decode()'s own equivalent test
    // asserts (test_v2_length_but_flag_not_set_is_treated_as_invalid,
    // CommonFW/test/test_power.c).
    set_power_frame_v2(msg.payload, SAFETY_LINK_POWER_FLAG_CALIBRATED, 111, 222, 333);
    msg.length = SAFETY_LINK_POWER_FRAME_LEN_V2;
    TEST_CHECK(safety_apply_power(&link, &msg) == true, "V2-length frame with COUNTS_VALID clear still decodes OK");
    TEST_CHECK(link.cached.power_counts_valid == false,
               "power_counts_valid stays false when the flag is clear, even at V2 length");
    TEST_CHECK(link.cached.power_channel_counts_avg[0] == 0 &&
               link.cached.power_channel_counts_avg[1] == 0 &&
               link.cached.power_channel_counts_avg[2] == 0,
               "counts_avg is zeroed, not the raw wire bytes, when the flag is clear -- "
               "the assertion that would catch a decoder trusting length over the flag");

    // A length that is neither V1 nor V2 must be rejected outright.
    msg.length = 56;
    link.stats.frame_errors = 0;
    TEST_CHECK(safety_apply_power(&link, &msg) == false, "a length that is neither V1 nor V2 is rejected");
    TEST_CHECK(link.stats.frame_errors == 1, "the rejection is counted as a frame error");
}

static void test_apply_status_v3_borrowed(void)
{
    TEST_SECTION("safety_apply_status -- V3 (26B) BORROWED status frame: absent-byte contract "
                 "reads as UNKNOWN (never a false 'not borrowed'), present byte decodes correctly, "
                 "and a V3->V1/V2 regression clears the stale known-flag (2026-09-03, TASK 1)");

    SafetyLinkClass link = make_link();
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */

    // V1 (23 bytes): no byte 24/25 at all -- must read as borrowed_known ==
    // false, the "not yet known" state, never a confident "not borrowed".
    set_status_frame(msg.payload, (uint8_t)(SAFETY_FLAG_TEMP_VALID), 123.5f, 24.0f, 0, 1.0f, 2.0f, 3.0f);
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V1 frame is accepted");
    TEST_CHECK(link.cached.borrowed_known == false, "V1 frame leaves borrowed_known false (no byte 24/25 to read)");

    // V2 (24 bytes): tx_dropped_sat is present, but STILL no byte 24/25 --
    // borrowed_known must still be false. This is the case that would look
    // like an off-by-one if the length check were written as ">= V2" instead
    // of an exact per-version match.
    msg.payload[23] = 9;
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V2;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V2 frame is accepted");
    TEST_CHECK(link.cached.borrowed_known == false, "V2 frame ALSO leaves borrowed_known false (byte 24/25 still absent)");

    // V3 (26 bytes), is_borrowed=true, a real committed zone index.
    msg.payload[24] = SAFETY_LINK_STATUS_FLAG2_BORROWED;
    msg.payload[25] = 1u;
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V3;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V3 (26-byte) frame is accepted");
    TEST_CHECK(link.cached.borrowed_known == true, "V3 frame sets borrowed_known true");
    TEST_CHECK(link.cached.borrowed == true, "V3 frame's flags2 bit0 becomes cached.borrowed");
    TEST_CHECK(link.cached.borrowed_zone_index == 1u, "V3 frame's byte 25 becomes borrowed_zone_index");

    // Same V3 frame but is_borrowed=false and the zone-unknown sentinel --
    // proves the bit/byte are read from the wire, not hard-coded true by
    // this decode path.
    msg.payload[24] = 0u;
    msg.payload[25] = SAFETY_LINK_BORROWED_ZONE_UNKNOWN;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "second V3 frame decodes");
    TEST_CHECK(link.cached.borrowed_known == true, "still borrowed_known == true (a V3 frame was received)");
    TEST_CHECK(link.cached.borrowed == false, "flags2 bit0 clear -> cached.borrowed == false");
    TEST_CHECK(link.cached.borrowed_zone_index == SAFETY_LINK_BORROWED_ZONE_UNKNOWN,
               "sentinel round-trips when the Pico itself doesn't know the zone");

    // Regression V3 -> V1: a peer that stops sending V3 (rollback, or an ESP
    // that stops confirming V3 support) must not leave a stale
    // borrowed_known=true pointing at the last V3 frame's now-stale bytes.
    set_status_frame(msg.payload, (uint8_t)(SAFETY_FLAG_TEMP_VALID), 123.5f, 24.0f, 0, 1.0f, 2.0f, 3.0f);
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V1 frame after a V3 frame is still accepted");
    TEST_CHECK(link.cached.borrowed_known == false,
               "a peer regressing from V3 to V1 mid-session clears the stale borrowed_known flag");
}

static void test_apply_status_v3_tc_config_reasserted(void)
{
    TEST_SECTION("safety_apply_status -- V3 (26B) TC_CONFIG_REASSERTED flags2 bit 2 (2026-09-23): "
                 "absent-byte contract reads as UNKNOWN, present byte decodes correctly and is "
                 "independent of bits 0/1, and a V3->V1 regression clears the stale known-flag");

    SafetyLinkClass link = make_link();
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */

    // V1 (23 bytes): no byte 24/25 at all -- must read as
    // tc_config_reasserted_known == false, never a confident "not
    // reasserted".
    set_status_frame(msg.payload, (uint8_t)(SAFETY_FLAG_TEMP_VALID), 123.5f, 24.0f, 0, 1.0f, 2.0f, 3.0f);
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V1 frame is accepted");
    TEST_CHECK(link.cached.tc_config_reasserted_known == false,
               "V1 frame leaves tc_config_reasserted_known false (no byte 24/25 to read)");

    // V3 (26 bytes), bit 2 set alongside bits 0/1 -- proves the new bit is
    // decoded independently, not aliased onto BORROWED/CJ_VALID.
    msg.payload[24] = (uint8_t)(SAFETY_LINK_STATUS_FLAG2_BORROWED | SAFETY_LINK_STATUS_FLAG2_CJ_VALID |
                                SAFETY_LINK_STATUS_FLAG2_TC_CONFIG_REASSERTED);
    msg.payload[25] = 1u;
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V3;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V3 (26-byte) frame is accepted");
    TEST_CHECK(link.cached.tc_config_reasserted_known == true, "V3 frame sets tc_config_reasserted_known true");
    TEST_CHECK(link.cached.tc_config_reasserted == true,
               "V3 frame's flags2 bit2 becomes cached.tc_config_reasserted");
    TEST_CHECK(link.cached.borrowed == true, "bit0 still decodes correctly alongside bit2");
    TEST_CHECK(link.cached.cj_valid == true, "bit1 still decodes correctly alongside bit2");

    // bit2 alone (0x04), bits 0/1 clear -- proves bit2 is decoded off its own
    // mask, not aliased onto BORROWED (0x01) or CJ_VALID (0x02): a decode
    // that mistakenly used either of those masks would read false here.
    msg.payload[24] = (uint8_t)(SAFETY_LINK_STATUS_FLAG2_TC_CONFIG_REASSERTED);
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "bit2-only V3 frame decodes");
    TEST_CHECK(link.cached.tc_config_reasserted == true, "bit2 alone still sets tc_config_reasserted true");
    TEST_CHECK(link.cached.borrowed == false, "bit0 clear alongside a lone bit2");
    TEST_CHECK(link.cached.cj_valid == false, "bit1 clear alongside a lone bit2");

    // bits 0/1 set (0x03), bit2 clear -- proves bit2 is decoded off its own
    // mask in the other direction: a decode that mistakenly used the
    // BORROWED or CJ_VALID mask in place of bit2 would read true here.
    msg.payload[24] = (uint8_t)(SAFETY_LINK_STATUS_FLAG2_BORROWED | SAFETY_LINK_STATUS_FLAG2_CJ_VALID);
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "bits0/1-only V3 frame decodes");
    TEST_CHECK(link.cached.tc_config_reasserted == false, "bit2 clear -> tc_config_reasserted false even with bits 0/1 set");
    TEST_CHECK(link.cached.borrowed == true, "bit0 still true");
    TEST_CHECK(link.cached.cj_valid == true, "bit1 still true");

    // Same V3 frame but bit 2 clear -- proves the bit is read from the wire,
    // not hard-coded true by this decode path.
    msg.payload[24] = 0u;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "second V3 frame decodes");
    TEST_CHECK(link.cached.tc_config_reasserted_known == true, "still known == true (a V3 frame was received)");
    TEST_CHECK(link.cached.tc_config_reasserted == false, "flags2 bit2 clear -> cached.tc_config_reasserted == false");

    // Regression V3 -> V1: a peer that stops sending V3 must not leave a
    // stale tc_config_reasserted_known=true pointing at the last V3 frame's
    // now-stale bytes.
    set_status_frame(msg.payload, (uint8_t)(SAFETY_FLAG_TEMP_VALID), 123.5f, 24.0f, 0, 1.0f, 2.0f, 3.0f);
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V1 frame after a V3 frame is still accepted");
    TEST_CHECK(link.cached.tc_config_reasserted_known == false,
               "a peer regressing from V3 to V1 mid-session clears the stale tc_config_reasserted_known flag");
}

static void test_apply_status_v3_active_slot(void)
{
    TEST_SECTION("safety_apply_status -- V3 (26B) ACTIVE_SLOT_KNOWN/ACTIVE_SLOT_B flags2 bits 3/4 "
                 "(2026-09-23, docs/PICO_AUTO_UPDATE.md:64): absent-byte contract reads as "
                 "UNKNOWN, present byte decodes A/B correctly and is independent of bits 0/1/2, and "
                 "a V3->V1 regression clears the stale known-flag");

    // Pinned so this test cannot pass by tautology against the very macros
    // the decoder itself uses to interpret payload[24]: the slot-A/slot-B
    // cases below deliberately use raw hex literals for the slot bits, not
    // these macros, so a swap of the macro values in safety_link.h is
    // caught rather than silently moving both sides together.
    _Static_assert(SAFETY_LINK_STATUS_FLAG2_ACTIVE_SLOT_KNOWN == 0x08u,
                   "test_apply_status_v3_active_slot's raw literals (0x08u/0x18u) assume this value");
    _Static_assert(SAFETY_LINK_STATUS_FLAG2_ACTIVE_SLOT_B == 0x10u,
                   "test_apply_status_v3_active_slot's raw literals (0x08u/0x18u) assume this value");

    SafetyLinkClass link = make_link();
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */

    // V1 (23 bytes): no byte 24/25 at all -- must read as
    // pico_active_slot_known == false, never a confident slot A.
    set_status_frame(msg.payload, (uint8_t)(SAFETY_FLAG_TEMP_VALID), 123.5f, 24.0f, 0, 1.0f, 2.0f, 3.0f);
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V1 frame is accepted");
    TEST_CHECK(link.cached.pico_active_slot_known == false,
               "V1 frame leaves pico_active_slot_known false (no byte 24/25 to read)");

    // V3 (26 bytes), bits 3+4 set (KNOWN + slot B, raw literal 0x18u) --
    // proves the new bits are decoded independently, not aliased onto any
    // existing flag. Bits 0/1 still use their own macros here since this
    // case isn't testing THEM against a swap.
    msg.payload[24] = (uint8_t)(SAFETY_LINK_STATUS_FLAG2_BORROWED | SAFETY_LINK_STATUS_FLAG2_CJ_VALID |
                                SAFETY_LINK_STATUS_FLAG2_TC_CONFIG_REASSERTED | 0x18u);
    msg.payload[25] = 1u;
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V3;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V3 (26-byte) frame is accepted");
    TEST_CHECK(link.cached.pico_active_slot_known == true, "V3 frame sets pico_active_slot_known true");
    TEST_CHECK(link.cached.pico_active_slot_is_b == true,
               "V3 frame's flags2 bit4 becomes cached.pico_active_slot_is_b (slot B)");
    TEST_CHECK(link.cached.borrowed == true, "bit0 still decodes correctly alongside bits3/4");
    TEST_CHECK(link.cached.cj_valid == true, "bit1 still decodes correctly alongside bits3/4");
    TEST_CHECK(link.cached.tc_config_reasserted == true, "bit2 still decodes correctly alongside bits3/4");

    // KNOWN set, B clear -- slot A -- proves bit4 is read off its own mask,
    // not hard-coded true whenever bit3 is set. Raw literal 0x08u, not the
    // macro: see the _Static_assert block above.
    msg.payload[24] = 0x08u;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "KNOWN-only V3 frame decodes");
    TEST_CHECK(link.cached.pico_active_slot_known == true, "KNOWN bit alone sets pico_active_slot_known true");
    TEST_CHECK(link.cached.pico_active_slot_is_b == false, "B bit clear -> pico_active_slot_is_b false (slot A)");

    // B set, KNOWN clear -- a wire value that should never actually occur
    // (link_frame_pack_status() never sets B without KNOWN), but the decode
    // must still read it off its own mask rather than inferring KNOWN from
    // B, matching the sender-side contract precisely.
    msg.payload[24] = (uint8_t)SAFETY_LINK_STATUS_FLAG2_ACTIVE_SLOT_B;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "B-only V3 frame decodes");
    TEST_CHECK(link.cached.pico_active_slot_known == false, "KNOWN clear even with B set");
    TEST_CHECK(link.cached.pico_active_slot_is_b == true, "B bit decodes true off its own mask regardless");

    // Regression V3 -> V1: a peer that stops sending V3 must not leave a
    // stale pico_active_slot_known=true pointing at the last V3 frame's
    // now-stale bytes.
    set_status_frame(msg.payload, (uint8_t)(SAFETY_FLAG_TEMP_VALID), 123.5f, 24.0f, 0, 1.0f, 2.0f, 3.0f);
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "V1 frame after a V3 frame is still accepted");
    TEST_CHECK(link.cached.pico_active_slot_known == false,
               "a peer regressing from V3 to V1 mid-session clears the stale pico_active_slot_known flag");
}

static void test_safety_tc_is_separate_physical_sensor_predicate(void)
{
    TEST_SECTION("safety_tc_is_separate_physical_sensor() -- ROADMAP.md 'Safety TC display "
                 "audit, 2026-09-05' shared predicate: fail-to-shown. Suppressed ONLY for link "
                 "down or CONFIRMED borrowed (borrowed_known + borrowed); an older Pico that has "
                 "never confirmed V3 (borrowed_known false) must still show.");

    safety_link_status_t st;
    memset(&st, 0, sizeof(st));

    // Link down: suppressed regardless of the borrowed bits.
    st.link_up = false;
    st.borrowed_known = true;
    st.borrowed = false;
    TEST_CHECK(safety_tc_is_separate_physical_sensor(&st) == false,
               "link down suppresses even with borrowed_known/borrowed looking favorable");

    // Link up, V3 confirmed, BORROWED_ZONE/BOTH (borrowed == true): suppressed.
    st.link_up = true;
    st.borrowed_known = true;
    st.borrowed = true;
    TEST_CHECK(safety_tc_is_separate_physical_sensor(&st) == false,
               "confirmed BORROWED_ZONE/BOTH suppresses");

    // Link up, V3 confirmed, not borrowed (tc_source == SAFETY_TC_SOURCE_OWN_J7): shows.
    st.link_up = true;
    st.borrowed_known = true;
    st.borrowed = false;
    TEST_CHECK(safety_tc_is_separate_physical_sensor(&st) == true,
               "link up + borrowed_known + !borrowed shows");

    // Link up, but an older Pico (or one that hasn't confirmed V3 yet):
    // borrowed_known false is UNKNOWN, not confirmed borrowed, so it must
    // fail to shown rather than fail to hidden.
    st.link_up = true;
    st.borrowed_known = false;
    st.borrowed = false;
    TEST_CHECK(safety_tc_is_separate_physical_sensor(&st) == true,
               "borrowed_known false (pre-V3 Pico) shows -- unknown is not the same as "
               "confirmed borrowed, and this predicate fails to shown, not to hidden");

    // NULL is a safe "nothing to show", not a crash.
    TEST_CHECK(safety_tc_is_separate_physical_sensor(NULL) == false, "NULL status suppresses");
}

static void test_apply_status_temp_valid_flag_is_sole_authority(void)
{
    TEST_SECTION("safety_apply_status -- SAFETY_FLAG_TEMP_VALID is the ONLY thing that "
                 "makes tc_temp_c/cj_temp_c trusted; a plausible-looking float with the "
                 "flag clear must still read back as NaN, not as a real temperature");

    SafetyLinkClass link = make_link();
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;

    // Flag SET: a live-looking reading passes through untouched.
    set_status_frame(msg.payload, (uint8_t)SAFETY_FLAG_TEMP_VALID, 950.25f, 22.0f, 0, 0, 0, 0);
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "decode succeeds");
    TEST_CHECK(link.cached.tc_temp_c == 950.25f, "TEMP_VALID set: tc_temp_c is trusted as-sent");
    TEST_CHECK(link.cached.cj_temp_c == 22.0f, "TEMP_VALID set: cj_temp_c is trusted as-sent");

    // Flag CLEAR: even a firmware bug that "helpfully" sent a real-looking
    // number instead of NaN must not leak through -- this is exactly the
    // gap a bad decode here would hand an operator: a plausible kiln
    // temperature that is not actually being reported as valid.
    set_status_frame(msg.payload, 0x00, 950.25f, 22.0f, 0, 0, 0, 0);
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "decode still succeeds");
    TEST_CHECK(isnan(link.cached.tc_temp_c), "TEMP_VALID clear: tc_temp_c is forced to NaN despite a real-looking payload float");
    TEST_CHECK(isnan(link.cached.cj_temp_c), "TEMP_VALID clear: cj_temp_c is forced to NaN despite a real-looking payload float");
}

static void test_apply_status_ignores_peer_link_up_and_fault_bits(void)
{
    TEST_SECTION("safety_apply_status -- bits 0/1 (LINK_UP, FAULT) describe OUR view, "
                 "never the peer's -- whatever the Pico puts there is dropped, not trusted "
                 "(safety_link.h's own contract: those bits are ESP-owned)");

    SafetyLinkClass link = make_link();
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;

    // A peer that (incorrectly) sets both LINK_UP and FAULT alongside a
    // valid-temp flag must not have those two bits survive into our cache.
    uint8_t flags = (uint8_t)(SAFETY_FLAG_LINK_UP | SAFETY_FLAG_FAULT | SAFETY_FLAG_TEMP_VALID);
    set_status_frame(msg.payload, flags, 500.0f, 20.0f, 0, 0, 0, 0);
    TEST_CHECK(safety_apply_status(&link, &msg) == true, "decode succeeds");
    TEST_CHECK((link.cached.flags & SAFETY_FLAG_LINK_UP) == 0, "peer-sent LINK_UP bit is dropped, not cached");
    TEST_CHECK((link.cached.flags & SAFETY_FLAG_FAULT) == 0, "peer-sent FAULT bit is dropped, not cached");
    TEST_CHECK((link.cached.flags & SAFETY_FLAG_TEMP_VALID) != 0, "every OTHER flag bit (TEMP_VALID here) still passes through");
}

// ---------------------------------------------------------------------
// safety_apply_fw_version() / safety_link_get_peer_build_status() --
// TODO.md 9.6's "show the safety processor's build commit/date on the OTA
// page" item. safety_link.h's own doc comment on peer_build_commit_len/
// peer_build_datetime_len is explicit that the wire strings are NOT
// null-terminated (kilnlink_announce.h's convention) -- these tests exist
// because ota_page.html now renders exactly these bytes, and a reader that
// assumed a C string here would read past a 64-byte buffer with no
// terminator in it at all.

// SAFETY_CMD_FW_VERSION payload layout (LINK_PROTOCOL.md sec 4 Frame C,
// safety_parse_fw_version() above): byte0=cmd, [1:2]=protocol LE,
// [3:4]=min_compatible LE, byte5=dirty, byte6=commit_len, commit bytes,
// datetime_len byte, datetime bytes, boot_id, config_version,
// [config_crc LE]. Returns the total length written.
static uint8_t set_fw_version_frame(uint8_t *p, bool dirty, const uint8_t *commit, uint8_t commit_len,
                                     const uint8_t *datetime, uint8_t datetime_len,
                                     uint8_t boot_id, uint8_t config_version, uint16_t config_crc)
{
    size_t i = 0;
    p[i++] = SAFETY_CMD_FW_VERSION;
    p[i++] = (uint8_t)(KILNLINK_PROTOCOL_VERSION & 0xFFu);
    p[i++] = (uint8_t)((KILNLINK_PROTOCOL_VERSION >> 8) & 0xFFu);
    p[i++] = (uint8_t)(KILNLINK_MIN_COMPATIBLE & 0xFFu);
    p[i++] = (uint8_t)((KILNLINK_MIN_COMPATIBLE >> 8) & 0xFFu);
    p[i++] = dirty ? 1u : 0u;
    p[i++] = commit_len;
    memcpy(&p[i], commit, commit_len);
    i += commit_len;
    p[i++] = datetime_len;
    memcpy(&p[i], datetime, datetime_len);
    i += datetime_len;
    p[i++] = boot_id;
    p[i++] = config_version;
    p[i++] = (uint8_t)(config_crc & 0xFFu);
    p[i++] = (uint8_t)((config_crc >> 8) & 0xFFu);
    return (uint8_t)i;
}

static void test_fw_version_unknown_before_any_frame_arrives(void)
{
    TEST_SECTION("safety_link_get_peer_build_status -- known is false until a FW_VERSION "
                 "frame has actually parsed far enough to report a build; the caller must "
                 "not trust commit/dirty/datetime before then (safety_link.h's own gating rule)");

    SafetyLinkClass link = make_link();
    link.initialized = true; // safety_link_get_peer_build_status() refuses ESP_ERR_INVALID_STATE otherwise
    bool known = true, dirty = true;
    uint8_t commit[64], commit_len = 0xFF, datetime[32], datetime_len = 0xFF;
    uint8_t config_version = 0xFF;
    uint16_t config_crc = 0xFFFF;

    TEST_CHECK(safety_link_get_peer_build_status(&link, &known, &dirty, commit, &commit_len,
                                                  datetime, &datetime_len, &config_version,
                                                  &config_crc) == ESP_OK,
               "accessor succeeds even with nothing received yet");
    TEST_CHECK(known == false, "a link with no FW_VERSION frame yet reports known=false");
}

static void test_fw_version_known_and_dirty_roundtrips(void)
{
    TEST_SECTION("safety_apply_fw_version -- a well-formed frame with dirty=1 and a short "
                 "commit/datetime round-trips through safety_link_get_peer_build_status "
                 "exactly, including the dirty flag ota_page.html marks with a '-dirty' suffix");

    SafetyLinkClass link = make_link();
    link.initialized = true; // safety_link_get_peer_build_status() refuses ESP_ERR_INVALID_STATE otherwise
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */

    const uint8_t commit_in[8] = "abcd123"; // 7 chars + NUL, but only commit_len (7) is meaningful
    const uint8_t datetime_in[5] = "12:00";
    msg.length = set_fw_version_frame(msg.payload, true, commit_in, 7, datetime_in, 5, 42, 3, 0xBEEF);

    safety_apply_fw_version(&link, &msg);

    bool known = false, dirty = false;
    uint8_t commit[64], commit_len = 0, datetime[32], datetime_len = 0;
    uint8_t config_version = 0;
    uint16_t config_crc = 0;
    TEST_CHECK(safety_link_get_peer_build_status(&link, &known, &dirty, commit, &commit_len,
                                                  datetime, &datetime_len, &config_version,
                                                  &config_crc) == ESP_OK, "accessor succeeds");
    TEST_CHECK(known == true, "known becomes true once a FW_VERSION frame parses far enough");
    TEST_CHECK(dirty == true, "the dirty bit set on the wire survives to the accessor");
    TEST_CHECK(commit_len == 7, "commit_len matches exactly what was sent, not a strlen guess");
    TEST_CHECK(memcmp(commit, commit_in, 7) == 0, "commit bytes match exactly");
    TEST_CHECK(datetime_len == 5, "datetime_len matches exactly what was sent");
    TEST_CHECK(memcmp(datetime, datetime_in, 5) == 0, "datetime bytes match exactly");
    TEST_CHECK(config_version == 3, "config_version passes through");
    TEST_CHECK(config_crc == 0xBEEF, "config_crc passes through");
}

// ---------------------------------------------------------------------
// RELAY_LIFE_BUDGET.md -- K4 edge counting off consecutive
// GET_STATUS frames. relay_cycles_note_safety_edge() is faked as a plain
// counter above; these tests pin how many times safety_apply_status() (and
// safety_apply_fw_version()'s boot_id_changed branch) call it.
// ---------------------------------------------------------------------

static void send_status_with_relay_bit(SafetyLinkClass *link, uart_proto_message_t *msg, bool relay_on)
{
    uint8_t flags = (uint8_t)(SAFETY_FLAG_TEMP_VALID | (relay_on ? SAFETY_FLAG_RELAY : 0));
    set_status_frame(msg->payload, flags, 100.0f, 20.0f, 0, 0, 0, 0);
    msg->length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    TEST_CHECK(safety_apply_status(link, msg) == true, "status frame decodes");
}

static void test_k4_edge_counting_off_on_on_off_counts_two(void)
{
    TEST_SECTION("safety_apply_status -- K4 edge counting: off, on, on, off counts exactly "
                 "TWO edges (one real transition each way; the repeated 'on' frame is not a "
                 "second edge)");

    s_stub_relay_cycles_safety_edge_calls = 0;
    SafetyLinkClass link = make_link();
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */

    send_status_with_relay_bit(&link, &msg, false); // off
    TEST_CHECK(s_stub_relay_cycles_safety_edge_calls == 0, "off -> off (relative to the unknown start) is not an edge");

    send_status_with_relay_bit(&link, &msg, true); // off -> on
    TEST_CHECK(s_stub_relay_cycles_safety_edge_calls == 1, "off -> on is the first edge");

    send_status_with_relay_bit(&link, &msg, true); // on -> on (repeat)
    TEST_CHECK(s_stub_relay_cycles_safety_edge_calls == 1, "on -> on (same state repeated) counts nothing new");

    send_status_with_relay_bit(&link, &msg, false); // on -> off
    TEST_CHECK(s_stub_relay_cycles_safety_edge_calls == 2, "on -> off is the second edge");
}

static void test_k4_edge_counting_first_frame_counts_zero(void)
{
    TEST_SECTION("safety_apply_status -- K4 edge counting: the very FIRST status frame this "
                 "link ever sees counts ZERO edges, however K4 reads -- there is no prior "
                 "observed state to compare against (RELAY_LIFE_BUDGET.md's "
                 "'unknown, not off' starting state)");

    s_stub_relay_cycles_safety_edge_calls = 0;
    SafetyLinkClass link = make_link();
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */

    // First observation reads K4 ON. If the tracked "previous" state
    // defaulted to false/off instead of genuinely unknown, this would be
    // wrongly counted as an off->on edge.
    send_status_with_relay_bit(&link, &msg, true);
    TEST_CHECK(s_stub_relay_cycles_safety_edge_calls == 0,
               "first-ever frame resyncs silently, counting zero edges even though K4 reads ON");
    TEST_CHECK(link.safety_relay_state_known == true, "state is now known, for the NEXT frame to compare against");
    TEST_CHECK(link.safety_relay_state == true, "and it correctly remembers ON");
}

static void test_pico_boot_id_change_logs_once(void)
{
    TEST_SECTION("safety_apply_fw_version -- a boot_id change logs old and new boot_id exactly once");
    SafetyLinkClass link = make_link();
    uart_proto_message_t fw_msg;
    memset(&fw_msg, 0, sizeof(fw_msg));
    fw_msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    fw_msg.length = set_fw_version_frame(fw_msg.payload, false, NULL, 0, NULL, 0, /*boot_id=*/7, 0, 0);
    safety_apply_fw_version(&link, &fw_msg);
    esp_log_test_capture_reset();
    fw_msg.length = set_fw_version_frame(fw_msg.payload, false, NULL, 0, NULL, 0, /*boot_id=*/9, 0, 0);
    safety_apply_fw_version(&link, &fw_msg);
    TEST_CHECK(esp_log_test_capture_contains("boot_id 7 -> 9"), "reboot logs old and new boot_id");
    TEST_CHECK(g_esp_log_capture_count == 1, "exactly one log line for the change");
    esp_log_test_capture_reset();
    safety_apply_fw_version(&link, &fw_msg);
    TEST_CHECK(g_esp_log_capture_count == 0, "repeat of the same boot_id logs nothing");
}

static void test_k4_edge_counting_boot_id_change_counts_zero(void)
{
    TEST_SECTION("safety_apply_fw_version -- a Pico boot_id change forgets the tracked K4 "
                 "state (same 'reset one side of a producer/consumer pair' hazard as "
                 "trip_last_seq): the first status frame after the reboot must not be compared "
                 "against a stale pre-reboot memory, so it counts zero edges regardless of "
                 "whether K4's reported state actually changed across the reboot");

    s_stub_relay_cycles_safety_edge_calls = 0;
    SafetyLinkClass link = make_link();
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */

    // Establish a known state: K4 OFF.
    send_status_with_relay_bit(&link, &msg, false);
    TEST_CHECK(s_stub_relay_cycles_safety_edge_calls == 0, "setup: first frame, zero edges");
    TEST_CHECK(link.safety_relay_state_known == true, "setup: state now known (off)");

    // The Pico reboots -- a FW_VERSION frame with a NEW boot_id arrives.
    uart_proto_message_t fw_msg;
    memset(&fw_msg, 0, sizeof(fw_msg));
    fw_msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    fw_msg.length = set_fw_version_frame(fw_msg.payload, false, NULL, 0, NULL, 0, /*boot_id=*/42,
                                          /*config_version=*/0, /*config_crc=*/0);
    safety_apply_fw_version(&link, &fw_msg);
    TEST_CHECK(link.pico_boot_id_known == true && link.pico_boot_id == 42, "setup: boot_id learned");
    TEST_CHECK(link.safety_relay_state_known == false,
               "the FIRST FW_VERSION frame (pico_boot_id was not known before) already counts as "
               "a 'boot_id changed' event and forgets the tracked K4 state -- correct, since this "
               "ESP has no baseline to trust either way yet");

    // Next status frame reads K4 ON -- must resync silently (zero edges),
    // exactly like the very-first-frame case, not report an off->on edge
    // just because the last REMEMBERED state (from before the reboot) was off.
    send_status_with_relay_bit(&link, &msg, true);
    TEST_CHECK(s_stub_relay_cycles_safety_edge_calls == 0,
               "post-reboot resync frame counts zero edges, even though K4 now reads ON and the "
               "pre-reboot memory was OFF");

    // Now establish this boot's baseline and change boot_id AGAIN, to prove
    // the reset fires on a genuine SUBSEQUENT boot_id change too, not only
    // the first-ever one.
    send_status_with_relay_bit(&link, &msg, true); // on -> on, still resynced, no new edge
    TEST_CHECK(s_stub_relay_cycles_safety_edge_calls == 0, "second frame this boot: still just a repeat, no edge");

    fw_msg.length = set_fw_version_frame(fw_msg.payload, false, NULL, 0, NULL, 0, /*boot_id=*/43,
                                          /*config_version=*/0, /*config_crc=*/0); // a genuinely different boot_id
    safety_apply_fw_version(&link, &fw_msg);
    TEST_CHECK(link.safety_relay_state_known == false, "a later, genuine boot_id change also resets tracking");

    send_status_with_relay_bit(&link, &msg, false); // reads OFF this time
    TEST_CHECK(s_stub_relay_cycles_safety_edge_calls == 0,
               "resync after the SECOND reboot also counts zero edges, despite differing from the "
               "immediately-prior remembered state (on)");
}

// kilnlink audit 2026-10-09 M1: the 8-bit boot_id repeats 1 boot in 256, so
// a Pico reboot must ALSO be caught by its DIAG uptime_ms stepping backwards.
static void apply_diag_uptime_rx(SafetyLinkClass *link, uint32_t uptime_ms, uint32_t rx_ms)
{
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    msg.rx_ms = rx_ms; /* REBOOTFX3 LOW-2: receive-time stamp, independent of the (fake) drain tick */
    set_diag_frame(msg.payload, 0u, 0u);
    safety_put_u32_le(&msg.payload[6], uptime_ms);
    msg.length = SAFETY_LINK_DIAG_FRAME_LEN;
    TEST_CHECK(safety_apply_diag(link, &msg) == true, "DIAG frame applied");
}

static void apply_diag_uptime(SafetyLinkClass *link, uint32_t uptime_ms)
{
    apply_diag_uptime_rx(link, uptime_ms, (uint32_t)s_fake_tick_count);
}

// REBOOTFX3 LOW-2 / INFO-1: elapsed comes from the UART receive stamp, not the drain tick.
static void test_pico_uptime_uses_receive_time_not_drain_time(void)
{
    TEST_SECTION("safety_apply_diag -- baseline DIAG drained late but received on time is not a reboot "
                 "across the Pico's 2^32 wrap (REBOOTFX3 INFO-1)");
    SafetyLinkClass link = make_link();
    uart_proto_message_t fw_msg;
    memset(&fw_msg, 0, sizeof(fw_msg));
    fw_msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    fw_msg.length = set_fw_version_frame(fw_msg.payload, false, NULL, 0, NULL, 0, /*boot_id=*/42,
                                          /*config_version=*/0, /*config_crc=*/0);
    safety_apply_fw_version(&link, &fw_msg);
    link.reannounce_pending = false;
    link.diag_reannounce_count = SAFETY_DIAG_REANNOUNCE_MAX;
    TickType_t saved_tick = s_fake_tick_count;

    // Baseline: Pico uptime 1 s before its wrap, received at t=1000 but drained 2.5 s late (t=3500).
    s_fake_tick_count = 3500u;
    apply_diag_uptime_rx(&link, UINT32_MAX - 999u, 1000u);
    // Current DIAG: 5 s after the baseline reception, Pico on schedule (wrapped to 4000), drained at t=6000.
    s_fake_tick_count = 6000u;
    apply_diag_uptime_rx(&link, 4000u, 6000u);
    TEST_CHECK(link.pico_reboot_by_uptime_count == 0u,
               "late-drained baseline, on-time receive: Pico wrap is not a reboot");

    // A real reboot is still caught by receive-time elapsed.
    s_fake_tick_count = 7000u;
    apply_diag_uptime_rx(&link, 100u, 7000u);
    TEST_CHECK(link.pico_reboot_by_uptime_count == 1u, "real reboot still counted with receive stamps");
    s_fake_tick_count = saved_tick;
}

static void test_pico_reboot_detected_by_uptime_regression(void)
{
    TEST_SECTION("safety_apply_diag -- a DIAG uptime_ms regression is a Pico reboot even when "
                 "the 8-bit boot_id repeats (kilnlink audit 2026-10-09 M1)");

    TEST_CHECK(safety_pico_uptime_behind_expected(600000u, 0u, 1500u), "backwards step regresses");
    TEST_CHECK(!safety_pico_uptime_behind_expected(5000u, 0u, 5000u), "equal (duplicate frame) does not");
    TEST_CHECK(!safety_pico_uptime_behind_expected(5000u, 0u, 6000u), "forward step does not");
    TEST_CHECK(!safety_pico_uptime_behind_expected(5000u, 0u, 4000u), "small step back inside the 2 s tolerance does not");
    TEST_CHECK(safety_pico_uptime_behind_expected(5000u, 1000u, 2999u), "step back past the tolerance is a reboot");
    // REBOOTFX2 LOW-3: a drain delay / frozen DIAG has a large now_ms (above elapsed + tol): not a reboot.
    TEST_CHECK(!safety_pico_uptime_behind_expected(600000u, 1000u, 600000u - 3500u),
               "LOW-3: frozen uptime far above the elapsed time is not a reboot");
    TEST_CHECK(!safety_pico_uptime_behind_expected(600000u, 0u, 590000u),
               "LOW-3: late-drained DIAG (uptime well above elapsed) is not a reboot");
    // LOW-1: a long outage on a Pico that kept running is on schedule; a repeat-id reboot whose new uptime
    // already passed the OLD baseline is still behind the EXPECTED uptime.
    TEST_CHECK(!safety_pico_uptime_behind_expected(600000u, 300000u, 900100u), "kept running over a long outage: not a reboot");
    TEST_CHECK(safety_pico_uptime_behind_expected(20000u, 300000u, 100000u),
               "LOW-1: new uptime (100 s) passed the old baseline (20 s) but is behind baseline+elapsed (320 s)");
    // LOW-2: the 49.7-day wrap, with the outage straddling it by more than the old 120 s band.
    TEST_CHECK(!safety_pico_uptime_behind_expected(UINT32_MAX - 600000u, 900000u, 300000u - 1u),
               "LOW-2: outage spanning the wrap (-600 s .. +300 s) is not a reboot");
    TEST_CHECK(safety_pico_uptime_behind_expected(UINT32_MAX - 600000u, 900000u, 1500u),
               "a reboot across the wrap is still caught");
    // OLDPOOLA LOW/MED-2: 31-day baseline (> 2^31 ms) then reboot to a small uptime is still caught.
    TEST_CHECK(safety_pico_uptime_behind_expected(0xA0000000u, 100000u, 500u),
               "LOW/MED-2: reboot from a 31-day baseline is caught");
    TEST_CHECK(!safety_pico_uptime_behind_expected(0xA0000000u, 100000u, 0xA0000000u + 100000u + 50u),
               "LOW/MED-2: on-schedule 31-day baseline is not a reboot");
    TEST_CHECK(!safety_pico_uptime_behind_expected(1000u, 0u, 500u),
               "small step back inside tolerance on a young Pico is not a reboot");
    // REBOOTFX3 INFO-2: continuity-window boundaries (kills back<tol, dropped 200 ppm term, fwd<tol).
    TEST_CHECK(!safety_pico_uptime_behind_expected(2000u, 0u, 0u), "INFO-2: back == tol is not a reboot");
    TEST_CHECK(!safety_pico_uptime_behind_expected(0u, 1000000u, 1000000u - 2100u),
               "INFO-2: tol includes the 200 ppm term (2200 at 1000 s)");
    TEST_CHECK(!safety_pico_uptime_behind_expected(UINT32_MAX - 999u, 1000u, 2000u),
               "INFO-2: fwd == tol across the wrap is not a reboot");
    // INFO-4: bound boundary (tol = 2000 at elapsed 1000).
    TEST_CHECK(safety_pico_uptime_behind_expected(600000u, 1000u, 1000u + 2000u),
               "INFO-4: now == elapsed + tol is a reboot");
    TEST_CHECK(!safety_pico_uptime_behind_expected(600000u, 1000u, 1000u + 2000u + 1u),
               "INFO-4: now == elapsed + tol + 1 is not a reboot");
    TEST_CHECK(safety_pico_uptime_behind_expected(1000u, 0x90000000u, 1000u + 0x90000000u),
               "elapsed >= 2^31 ms: modular difference meaningless, in doubt count a reboot");

    s_stub_relay_cycles_safety_edge_calls = 0;
    SafetyLinkClass link = make_link();
    uart_proto_message_t fw_msg;
    memset(&fw_msg, 0, sizeof(fw_msg));
    fw_msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    fw_msg.length = set_fw_version_frame(fw_msg.payload, false, NULL, 0, NULL, 0, /*boot_id=*/42,
                                          /*config_version=*/0, /*config_crc=*/0);
    safety_apply_fw_version(&link, &fw_msg);
    link.reannounce_pending = false;
    // These 30-byte DIAGs would otherwise owe the bounded DIAG-driven re-announce; isolate the uptime path.
    link.diag_reannounce_count = SAFETY_DIAG_REANNOUNCE_MAX;

    apply_diag_uptime(&link, 600000u);
    apply_diag_uptime(&link, 601000u);
    link.cached.trip_event_ever_received = true;
    link.cached.trip_last_seq = 3u;
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    send_status_with_relay_bit(&link, &msg, true);
    TEST_CHECK(link.safety_relay_state_known == true, "setup: relay baseline known");
    TEST_CHECK(link.pico_reboot_by_uptime_count == 0u, "rising uptime is not a reboot");
    TEST_CHECK(link.reannounce_pending == false, "rising uptime owes no re-announce");

    // The Pico reboots and draws the SAME boot_id 42: FW_VERSION alone sees no change.
    safety_apply_fw_version(&link, &fw_msg);
    TEST_CHECK(link.cached.trip_last_seq == 3u, "same boot_id: FW_VERSION path alone resets nothing");
    apply_diag_uptime(&link, 1500u);
    TEST_CHECK(link.pico_reboot_by_uptime_count == 1u, "uptime regression counted as a reboot");
    TEST_CHECK(link.cached.trip_last_seq == 0u && link.cached.trip_event_ever_received == false,
               "trip_seq dedup forgotten (the new boot restarts trip_seq at 0)");
    TEST_CHECK(link.safety_relay_state_known == false, "relay-edge baseline forgotten");
    TEST_CHECK(link.reannounce_pending == true, "ANNOUNCE_VERSION re-burst owed to the new boot");

    link.reannounce_pending = false;
    link.diag_reannounce_count = SAFETY_DIAG_REANNOUNCE_MAX;
    apply_diag_uptime(&link, 2500u);
    TEST_CHECK(link.pico_reboot_by_uptime_count == 1u && link.reannounce_pending == false,
               "the new boot's rising uptime is not a second reboot");

    // The FW_VERSION of the rebooted boot (same id 42) arrived: the uptime-noted flag is consumed.
    fw_msg.length = set_fw_version_frame(fw_msg.payload, false, NULL, 0, NULL, 0, /*boot_id=*/42,
                                          /*config_version=*/0, /*config_crc=*/0);
    safety_apply_fw_version(&link, &fw_msg);
    // A boot_id change clears the baseline, so the first DIAG of that boot never
    // double-counts against the previous boot's uptime.
    fw_msg.length = set_fw_version_frame(fw_msg.payload, false, NULL, 0, NULL, 0, /*boot_id=*/43,
                                          /*config_version=*/0, /*config_crc=*/0);
    safety_apply_fw_version(&link, &fw_msg);
    TEST_CHECK(link.pico_uptime_baseline_known == false, "boot_id change clears the uptime baseline");
    apply_diag_uptime(&link, 900u);
    TEST_CHECK(link.pico_reboot_by_uptime_count == 1u, "first DIAG after a boot_id change seeds, not counts");
}

static void test_fw_version_frame_too_short_for_min_compatible_leaves_peer_unknown(void)
{
    TEST_SECTION("safety_apply_fw_version -- a frame from a peer built BEFORE the "
                 "min_compatible field existed (payload shorter than 5 bytes, so bytes "
                 "3..4 do not exist on the wire at all) must NOT be read as "
                 "min_compatible=0/'compatible with everything'. The safe interpretation "
                 "is 'unknown', same as no FW_VERSION frame having arrived yet -- "
                 "peer_version_known must stay false so the fail-closed "
                 "version_mismatch = !peer_version_known || !peer_version_compatible "
                 "check (safety_link_poll.c) still asserts the link fault.");

    SafetyLinkClass link = make_link();
    link.initialized = true;
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */

    // A pre-min_compatible ANNOUNCE/FW_VERSION frame carried only cmd(1) +
    // protocol(2) = 3 bytes total -- one short of the 5 needed to reach
    // offset 3..4 where min_compatible now lives.
    msg.payload[0] = 0x0B; // GET_FW_VERSION reply cmd id (irrelevant to the parser)
    msg.payload[1] = 5;    // protocol_version low byte
    msg.payload[2] = 0;    // protocol_version high byte
    msg.length = 3;

    safety_apply_fw_version(&link, &msg);

    TEST_CHECK(link.peer_version_known == false,
               "too-short frame (no room for min_compatible) leaves peer_version_known "
               "false, NOT true-with-min_compatible-defaulted-to-0 -- an all-zero struct "
               "field must never be misread as 'peer accepts everything'");
    TEST_CHECK(link.peer_version_compatible == false,
               "the compatibility verdict itself is also left at its safe (false) default, "
               "never flipped to true by a frame that never supplied enough bytes to judge it");

    // A frame with EXACTLY 5 bytes (the boundary) DOES carry min_compatible
    // and must be accepted -- this is not "any short frame is refused",
    // it is specifically "a frame that cannot possibly contain the field
    // is not misread as though it did".
    SafetyLinkClass link2 = make_link();
    link2.initialized = true;
    uart_proto_message_t msg2;
    memset(&msg2, 0, sizeof(msg2));
    msg2.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    msg2.payload[0] = 0x0B;
    msg2.payload[1] = 5; msg2.payload[2] = 0; // protocol_version = 5
    msg2.payload[3] = 3; msg2.payload[4] = 0; // min_compatible = 3
    msg2.length = 5;

    safety_apply_fw_version(&link2, &msg2);

    TEST_CHECK(link2.peer_version_known == true,
               "a frame that reaches exactly byte offset 4 (5 bytes total) DOES carry "
               "min_compatible and IS accepted as known -- the boundary is exclusive on "
               "the short side only");
    TEST_CHECK(link2.peer_protocol_version == 5 && link2.peer_min_compatible == 3,
               "min_compatible decodes correctly right at the minimum viable frame length");
}

static void test_fw_version_max_length_commit_and_datetime_no_truncation(void)
{
    TEST_SECTION("safety_apply_fw_version -- a MAXIMUM-length commit (64B) and datetime (32B), "
                 "neither NUL-terminated anywhere in the buffer, decode without truncation "
                 "or reading/writing past either destination");

    SafetyLinkClass link = make_link();
    link.initialized = true; // safety_link_get_peer_build_status() refuses ESP_ERR_INVALID_STATE otherwise
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */

    // Deliberately no zero byte anywhere in either buffer -- a reader that
    // treated this as a C string would run off the end looking for a NUL
    // that is never there (safety_link.h's documented wire convention).
    uint8_t commit_in[64];
    for (int i = 0; i < 64; i++) commit_in[i] = (uint8_t)('A' + (i % 26));
    uint8_t datetime_in[32];
    for (int i = 0; i < 32; i++) datetime_in[i] = (uint8_t)('a' + (i % 26));

    msg.length = set_fw_version_frame(msg.payload, false, commit_in, 64, datetime_in, 32, 1, 1, 0x1234);

    safety_apply_fw_version(&link, &msg);

    bool known = false, dirty = true;
    uint8_t commit[64], commit_len = 0, datetime[32], datetime_len = 0;
    uint8_t config_version = 0;
    uint16_t config_crc = 0;
    TEST_CHECK(safety_link_get_peer_build_status(&link, &known, &dirty, commit, &commit_len,
                                                  datetime, &datetime_len, &config_version,
                                                  &config_crc) == ESP_OK, "accessor succeeds");
    TEST_CHECK(known == true, "a max-length frame still reports known=true");
    TEST_CHECK(commit_len == 64, "a full 64-byte commit is NOT truncated");
    TEST_CHECK(memcmp(commit, commit_in, 64) == 0, "all 64 commit bytes match exactly, no overrun into the datetime field");
    TEST_CHECK(datetime_len == 32, "a full 32-byte datetime is NOT truncated");
    TEST_CHECK(memcmp(datetime, datetime_in, 32) == 0, "all 32 datetime bytes match exactly, no overrun past the destination");
}

static void test_fw_version_oversized_commit_len_is_capped(void)
{
    TEST_SECTION("safety_apply_fw_version -- a wire commit_len GREATER than the 64-byte "
                 "destination is capped, not copied whole (2026-08-27 stack-overflow fix's "
                 "own regression case, re-proven here through the accessor this OTA-page "
                 "feature now depends on)");

    SafetyLinkClass link = make_link();
    link.initialized = true; // safety_link_get_peer_build_status() refuses ESP_ERR_INVALID_STATE otherwise
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */

    uint8_t commit_in[100];
    for (int i = 0; i < 100; i++) commit_in[i] = (uint8_t)('X');
    const uint8_t datetime_in[4] = "2026";
    // commit_len byte says 100 (> KILNLINK_ANNOUNCE_MAX_COMMIT_LEN=64); the frame still
    // carries all 100 wire bytes so the offset math for datetime/boot_id/config stays
    // aligned -- see safety_parse_fw_version()'s comment on why the copy is capped but
    // the PARSE OFFSET still advances by the full wire length.
    msg.length = set_fw_version_frame(msg.payload, false, commit_in, 100, datetime_in, 4, 9, 2, 0x0042);

    safety_apply_fw_version(&link, &msg);

    bool known = false, dirty = false;
    uint8_t commit[64], commit_len = 0, datetime[32], datetime_len = 0;
    uint8_t config_version = 0;
    uint16_t config_crc = 0;
    TEST_CHECK(safety_link_get_peer_build_status(&link, &known, &dirty, commit, &commit_len,
                                                  datetime, &datetime_len, &config_version,
                                                  &config_crc) == ESP_OK, "accessor succeeds");
    TEST_CHECK(known == true, "an oversized-but-well-formed frame still reports known=true");
    TEST_CHECK(commit_len == 64, "an oversized commit_len (100) is capped to the 64-byte destination");
    TEST_CHECK(datetime_len == 4, "the datetime field decodes correctly despite the oversized commit -- "
               "the parse offset advanced by the FULL wire commit_len (100), not the capped copy (64)");
    TEST_CHECK(memcmp(datetime, datetime_in, 4) == 0, "datetime bytes are the real ones, not read from "
               "the middle of the over-long commit string");
    TEST_CHECK(config_version == 2, "fields after the oversized commit still decode correctly");
}

// Frame C drift pin, ESP side (CommonFW/README.md "Still open" note under the
// Frame C checklist item): safety_parse_fw_version() hand-rolls the parse of
// Frame C independently of CommonFW's kilnlink_fw_version_decode(). Feed it
// the output of the CommonFW ENCODER (the reference layout) and require it to
// recover every field, so a drift in either side's offsets turns this red.
static void check_fw_version_codec_encode_parses(const char *label, uint16_t proto, uint16_t minc,
                                                  uint8_t dirty, const char *commit, uint8_t commit_len,
                                                  const char *datetime, uint8_t datetime_len,
                                                  uint8_t boot_id, uint8_t config_version,
                                                  uint16_t config_crc)
{
    kilnlink_fw_version_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.protocol_version = proto;
    msg.min_compatible = minc;
    msg.dirty = dirty;
    msg.commit_len = commit_len;
    if (commit_len > 0) memcpy(msg.commit, commit, commit_len);
    msg.datetime_len = datetime_len;
    if (datetime_len > 0) memcpy(msg.datetime, datetime, datetime_len);
    msg.boot_id = boot_id;
    msg.config_version = config_version;
    msg.config_crc = config_crc;

    uint8_t wire[KILNLINK_FW_VERSION_MAX_LEN];
    kilnlink_fw_version_status_t st = KILNLINK_FW_VERSION_ERR_BUFFER_TOO_SMALL;
    size_t len = kilnlink_fw_version_encode(&msg, wire, sizeof(wire), &st);
    char what[160];
    snprintf(what, sizeof(what), "%s: codec encode succeeds", label);
    TEST_CHECK(len > 0 && st == KILNLINK_FW_VERSION_OK, what);
    if (len == 0) return;

    uint16_t o_proto = 0, o_minc = 0, o_crc = 0;
    uint8_t o_boot = 0, o_cv = 0, o_clen = 0, o_dlen = 0;
    bool o_have_boot = false, o_dirty = !dirty, o_have_build = false;
    uint8_t o_commit[64], o_datetime[32];
    memset(o_commit, 0, sizeof(o_commit));
    memset(o_datetime, 0, sizeof(o_datetime));
    bool ok = safety_parse_fw_version(wire, (uint8_t)len, &o_proto, &o_minc, &o_boot, &o_have_boot,
                                       &o_dirty, o_commit, &o_clen, o_datetime, &o_dlen, &o_cv,
                                       &o_crc, &o_have_build);
    snprintf(what, sizeof(what), "%s: safety_parse_fw_version accepts the codec's bytes", label);
    TEST_CHECK(ok && o_have_boot && o_have_build, what);
    snprintf(what, sizeof(what), "%s: protocol/min_compatible/dirty match", label);
    TEST_CHECK(o_proto == proto && o_minc == minc && o_dirty == (dirty != 0), what);
    snprintf(what, sizeof(what), "%s: commit and datetime bytes and lengths match", label);
    TEST_CHECK(o_clen == commit_len && o_dlen == datetime_len &&
                   memcmp(o_commit, commit, commit_len) == 0 &&
                   memcmp(o_datetime, datetime, datetime_len) == 0,
               what);
    snprintf(what, sizeof(what), "%s: boot_id/config_version/config_crc match", label);
    TEST_CHECK(o_boot == boot_id && o_cv == config_version && o_crc == config_crc, what);
}

static void test_fw_version_parse_matches_commonfw_codec(void)
{
    TEST_SECTION("Frame C drift pin -- safety_parse_fw_version() vs kilnlink_fw_version_encode()");

    char c64[KILNLINK_FW_VERSION_MAX_COMMIT_LEN];
    char d32[KILNLINK_FW_VERSION_MAX_DATETIME_LEN];
    for (size_t i = 0; i < sizeof(c64); i++) c64[i] = (char)('A' + (i % 26));
    for (size_t i = 0; i < sizeof(d32); i++) d32[i] = (char)('a' + (i % 26));

    check_fw_version_codec_encode_parses("typical", 7, 5, 1, "abc1234", 7, "2026-08-19T12:00:00Z", 20,
                                          9, 2, 0xBEEFu);
    check_fw_version_codec_encode_parses("empty strings", 7, 5, 0, "", 0, "", 0, 0, 0, 0);
    check_fw_version_codec_encode_parses("one-byte strings", 1, 1, 1, "x", 1, "y", 1, 1, 1, 1);
    check_fw_version_codec_encode_parses("commit only", 16, 13, 0, "deadbee", 7, "", 0, 200, 3, 0x0102u);
    check_fw_version_codec_encode_parses("datetime only", 16, 13, 1, "", 0, "2026-10-07", 10, 201, 4,
                                          0x0A0Bu);
    check_fw_version_codec_encode_parses("max-length strings (64 + 32)", 0xFFFEu, 0xFFFDu, 1, c64,
                                          KILNLINK_FW_VERSION_MAX_COMMIT_LEN, d32,
                                          KILNLINK_FW_VERSION_MAX_DATETIME_LEN, 0xFFu, 0xFFu, 0xFFFFu);
    check_fw_version_codec_encode_parses("endianness probe", 0x1234u, 0x5678u, 1, "c", 1, "d", 1,
                                          0x11, 0x22, 0x9ABCu);
}

static void test_versions_compatible_is_two_sided(void)
{
    TEST_SECTION("safety_link_versions_compatible -- both directions of the "
                 "min_compatible check must hold, not just one");

    TEST_CHECK(safety_link_versions_compatible(5, 3, 5, 3) == true, "identical versions are compatible");
    TEST_CHECK(safety_link_versions_compatible(10, 5, 3, 1) == false,
               "peer older than OUR min_compatible is rejected (peer_protocol=3 >= self_min_compatible=5 fails)");
    TEST_CHECK(safety_link_versions_compatible(3, 1, 10, 5) == false,
               "WE are older than the PEER's min_compatible is rejected too (self_protocol=3 >= peer_min_compatible=5 "
               "fails) -- a one-sided check would have missed this");
    TEST_CHECK(safety_link_versions_compatible(5, 3, 10, 3) == true,
               "a newer peer that still accepts our min_compatible remains compatible");
}

// --------------------------------------------------------------------------
// SAFETY_CMD_ROLLBACK_RESULT (0x25) stash -- opus review, "a late 0x25 must
// be surfaced, not dropped." Before this fix, safety_drain_inbox_ex()'s
// KILNLINK_ROLLBACK_RESULT_CMD case only ever captured the frame into an
// out-param; a frame arriving on any OTHER drain through this shared inbox
// (the ordinary GET_STATUS poll, or a later repeat of safety_link_send_
// rollback_ex()'s own send-burst) had no out-param wired up and was
// silently discarded, exactly the CONFIG_PAGE/COMMIT_CONFIG_REJECTED bug
// this file's own header comment already documents for those two frames.
// --------------------------------------------------------------------------

static uint8_t make_rollback_result_frame(uint8_t *payload, uint8_t accepted, uint8_t reason)
{
    kilnlink_rollback_result_t rr = { .accepted = accepted, .reason = reason };
    kilnlink_rollback_result_status_t enc_status = KILNLINK_ROLLBACK_RESULT_OK;
    size_t enc_len = kilnlink_rollback_result_encode(&rr, payload, KILNLINK_ROLLBACK_RESULT_LEN, &enc_status);
    assert(enc_len == KILNLINK_ROLLBACK_RESULT_LEN && "test setup: encode must succeed");
    return (uint8_t)enc_len;
}

static void test_rollback_result_late_frame_is_stashed_not_dropped(void)
{
    TEST_SECTION("safety_drain_inbox_ex -- a ROLLBACK_RESULT (0x25) frame arriving while nobody is "
                 "waiting for it is stashed, not silently dropped");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    msg.length = make_rollback_result_frame(msg.payload, /*accepted=*/0,
                                             KILNLINK_ROLLBACK_RESULT_REASON_SLOT_INVALID);

    fake_inbox_reset();
    fake_inbox_push(&msg);

    // Nobody is waiting for a rollback result -- both out-params NULL, the
    // exact shape safety_link_send_rollback_ex()'s inter-repeat drains and
    // the ordinary GET_STATUS poll both use.
    (void)safety_drain_inbox_ex(&link, 0, false, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);

    TEST_CHECK(link.has_stashed_rollback_result == true,
               "the frame is captured into the stash instead of being thrown away");
    TEST_CHECK(link.stashed_rollback_result.length == KILNLINK_ROLLBACK_RESULT_LEN,
               "the stashed copy is the frame that actually arrived");

    // Prove it is SURFACED, not just stored: safety_take_stashed_rollback_
    // result() -- the accessor safety_link_send_rollback_ex()'s boot_id
    // watch consults on every poll -- returns it, and decoding it produces
    // the exact refusal the peer sent.
    uart_proto_message_t taken;
    TEST_CHECK(safety_take_stashed_rollback_result(&link, &taken) == true, "the stash is consumable");
    TEST_CHECK(link.has_stashed_rollback_result == false,
               "taking it clears the stash -- a second take must not hand out the same frame twice");
    kilnlink_rollback_result_t decoded;
    TEST_CHECK(kilnlink_rollback_result_decode(taken.payload, taken.length, &decoded) == KILNLINK_ROLLBACK_RESULT_OK,
               "the taken frame decodes cleanly");
    TEST_CHECK(decoded.accepted == 0 && decoded.reason == KILNLINK_ROLLBACK_RESULT_REASON_SLOT_INVALID,
               "the surfaced refusal carries the exact reason the peer sent");
    TEST_CHECK(safety_link_rollback_infer_outcome(/*refusal_received=*/true, /*refusal_decoded_ok=*/true,
                                                   /*boot_id_changed=*/false) == SAFETY_LINK_ROLLBACK_OUTCOME_REFUSED,
               "feeding that surfaced evidence through the same inference the boot_id watch uses "
               "produces REFUSED -- end-to-end proof the late frame changes the reported outcome, "
               "not just that a struct field got set");
}

static void test_rollback_result_frame_is_not_stashed_when_someone_is_waiting(void)
{
    TEST_SECTION("safety_drain_inbox_ex -- a ROLLBACK_RESULT frame IS captured directly (not stashed) "
                 "when a caller is actively waiting for one -- the stash exists only for the unclaimed "
                 "case, it must not also swallow the frame a live waiter should see immediately");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    msg.length = make_rollback_result_frame(msg.payload, /*accepted=*/0, KILNLINK_ROLLBACK_RESULT_REASON_ARMED);

    fake_inbox_reset();
    fake_inbox_push(&msg);

    uart_proto_message_t result_msg;
    bool got_result = false;
    (void)safety_drain_inbox_ex(&link, 0, false, NULL, NULL, NULL, NULL, NULL, NULL, &result_msg, &got_result);

    TEST_CHECK(got_result == true, "an active waiter receives the frame through its own out-param");
    TEST_CHECK(link.has_stashed_rollback_result == false,
               "a frame handed directly to a waiting caller must NOT also sit in the stash -- "
               "otherwise a second, unrelated caller could later consume the SAME frame a second time");
}

// --------------------------------------------------------------------------
// SAFETY_CMD_PARAM (0x1E) / SAFETY_CMD_GET_PARAM (0x23), KILNLINK_PROTOCOL_
// VERSION 7 -- inbox stash coverage (5-byte found=0, 9-byte found=1/f32,
// 4-byte too-short and 10-byte too-long rejection) plus an end-to-end
// safety_link_get_param() param_id-mismatch test via the stubbed broadcast
// send/reply mechanism (s_stub_broadcast_*, used above by the link_reply_us
// tests). Modeled on make_rollback_result_frame() / test_rollback_result_
// late_frame_is_stashed_not_dropped() above.
// --------------------------------------------------------------------------

static uint8_t make_param_frame(uint8_t *payload, uint16_t param_id, uint8_t found, uint8_t type,
                                 const uint8_t *value, uint8_t value_len)
{
    kilnlink_param_t p;
    memset(&p, 0, sizeof(p));
    p.param_id = param_id;
    p.found = found;
    p.type = type;
    if (value && value_len) {
        memcpy(&p.value, value, value_len);
    }
    kilnlink_param_status_t enc_status = KILNLINK_PARAM_OK;
    size_t enc_len = kilnlink_param_encode(&p, payload, KILNLINK_PARAM_MAX_LEN, &enc_status);
    assert(enc_len >= KILNLINK_PARAM_HDR_LEN && "test setup: encode must succeed");
    return (uint8_t)enc_len;
}

static void test_param_frame_5_byte_found_zero_is_stashed(void)
{
    TEST_SECTION("safety_drain_inbox_ex -- a 5-byte PARAM frame (found=0, no value bytes) is "
                 "captured into the stash");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    msg.length = make_param_frame(msg.payload, /*param_id=*/0x0505, /*found=*/0,
                                   /*type=*/KILNLINK_PARAM_TYPE_U8, NULL, 0);
    TEST_CHECK(msg.length == KILNLINK_PARAM_HDR_LEN, "a found=0 reply is exactly the header, 5 bytes");

    fake_inbox_reset();
    fake_inbox_push(&msg);
    (void)safety_drain_inbox_ex(&link, 0, false, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);

    TEST_CHECK(link.has_stashed_param == true, "a 5-byte PARAM frame is stashed, not dropped");
    TEST_CHECK(link.stashed_param.length == KILNLINK_PARAM_HDR_LEN, "the stashed copy keeps its length");

    uart_proto_message_t taken;
    TEST_CHECK(safety_take_stashed_param(&link, &taken) == true, "the stash is consumable");
    TEST_CHECK(link.has_stashed_param == false, "taking it clears the stash");
    kilnlink_param_t decoded;
    TEST_CHECK(kilnlink_param_decode(taken.payload, taken.length, &decoded) == KILNLINK_PARAM_OK,
               "a found=0 frame decodes cleanly");
    TEST_CHECK(decoded.param_id == 0x0505 && decoded.found == 0, "decoded fields match what was sent");
}

static void test_param_frame_9_byte_found_one_f32_is_stashed(void)
{
    TEST_SECTION("safety_drain_inbox_ex -- a 9-byte PARAM frame (found=1, type=F32, 4 value bytes) "
                 "is captured into the stash");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    float f = 3.5f;
    uint8_t value[4];
    memcpy(value, &f, sizeof(value));

    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    msg.length = make_param_frame(msg.payload, /*param_id=*/0x0102, /*found=*/1,
                                   /*type=*/KILNLINK_PARAM_TYPE_F32, value, sizeof(value));
    TEST_CHECK(msg.length == KILNLINK_PARAM_MAX_LEN, "a found=1/F32 reply is the widest shape, 9 bytes");

    fake_inbox_reset();
    fake_inbox_push(&msg);
    (void)safety_drain_inbox_ex(&link, 0, false, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);

    TEST_CHECK(link.has_stashed_param == true, "a 9-byte PARAM frame is stashed, not dropped");
    TEST_CHECK(link.stashed_param.length == KILNLINK_PARAM_MAX_LEN, "the stashed copy keeps its length");

    uart_proto_message_t taken;
    TEST_CHECK(safety_take_stashed_param(&link, &taken) == true, "the stash is consumable");
    kilnlink_param_t decoded;
    TEST_CHECK(kilnlink_param_decode(taken.payload, taken.length, &decoded) == KILNLINK_PARAM_OK,
               "a found=1/F32 frame decodes cleanly");
    TEST_CHECK(decoded.param_id == 0x0102 && decoded.found == 1 && decoded.type == KILNLINK_PARAM_TYPE_F32,
               "decoded fields match what was sent");
    TEST_CHECK(decoded.value.f32_val == 3.5f, "the decoded value survives the round trip");
}

static void test_param_frame_4_byte_too_short_is_not_stashed(void)
{
    TEST_SECTION("safety_drain_inbox_ex -- a 4-byte frame with cmd byte KILNLINK_PARAM_CMD is too "
                 "short to be a real PARAM reply (below KILNLINK_PARAM_HDR_LEN) and must NOT be stashed");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    msg.length = KILNLINK_PARAM_HDR_LEN - 1;
    msg.payload[0] = KILNLINK_PARAM_CMD;

    fake_inbox_reset();
    fake_inbox_push(&msg);
    (void)safety_drain_inbox_ex(&link, 0, false, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);

    TEST_CHECK(link.has_stashed_param == false, "a too-short frame is not stashed");
}

static void test_param_frame_10_byte_too_long_is_not_stashed(void)
{
    TEST_SECTION("safety_drain_inbox_ex -- a 10-byte frame with cmd byte KILNLINK_PARAM_CMD is too "
                 "long to be a real PARAM reply (above KILNLINK_PARAM_MAX_LEN) and must NOT be stashed");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    msg.length = KILNLINK_PARAM_MAX_LEN + 1;
    msg.payload[0] = KILNLINK_PARAM_CMD;

    fake_inbox_reset();
    fake_inbox_push(&msg);
    (void)safety_drain_inbox_ex(&link, 0, false, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);

    TEST_CHECK(link.has_stashed_param == false, "a too-long frame is not stashed");
}

static void test_get_param_drops_reply_with_mismatched_param_id(void)
{
    TEST_SECTION("safety_link_get_param -- a PARAM reply carrying a DIFFERENT param_id than requested "
                 "(a very late reply to a prior call) is dropped as an error, never handed back as "
                 "this call's answer");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    s_stub_broadcast_send_succeeds = true;
    s_stub_broadcast_reply_push = true;
    s_stub_broadcast_advance_us = 500;
    memset(&s_stub_broadcast_reply_msg, 0, sizeof(s_stub_broadcast_reply_msg));
    s_stub_broadcast_reply_msg.length =
        make_param_frame(s_stub_broadcast_reply_msg.payload, /*param_id=*/0x9999, /*found=*/1,
                          KILNLINK_PARAM_TYPE_U8, (const uint8_t[]){ 7 }, 1);

    uint8_t out[KILNLINK_PARAM_MAX_LEN];
    size_t out_len = 0;
    esp_err_t err = safety_link_get_param(&link, /*param_id=*/0x0505, out, sizeof(out), &out_len);

    TEST_CHECK(err == ESP_FAIL, "a param_id mismatch must never be reported as success");
    TEST_CHECK(link.has_stashed_param == false, "the mismatched reply was consumed (taken), not left "
                                                 "sitting in the stash for a later caller to misread");
}

static void test_get_param_succeeds_with_matching_param_id(void)
{
    TEST_SECTION("safety_link_get_param -- a PARAM reply carrying the SAME param_id as requested "
                 "succeeds and hands back the raw frame bytes");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    s_stub_broadcast_send_succeeds = true;
    s_stub_broadcast_reply_push = true;
    s_stub_broadcast_advance_us = 500;
    memset(&s_stub_broadcast_reply_msg, 0, sizeof(s_stub_broadcast_reply_msg));
    s_stub_broadcast_reply_msg.length =
        make_param_frame(s_stub_broadcast_reply_msg.payload, /*param_id=*/0x0505, /*found=*/1,
                          KILNLINK_PARAM_TYPE_U8, (const uint8_t[]){ 7 }, 1);

    uint8_t out[KILNLINK_PARAM_MAX_LEN];
    size_t out_len = 0;
    esp_err_t err = safety_link_get_param(&link, /*param_id=*/0x0505, out, sizeof(out), &out_len);

    TEST_CHECK(err == ESP_OK, "a matching param_id succeeds");
    TEST_CHECK(out_len == s_stub_broadcast_reply_msg.length, "the raw reply length is handed back unchanged");
    kilnlink_param_t decoded;
    TEST_CHECK(kilnlink_param_decode(out, out_len, &decoded) == KILNLINK_PARAM_OK,
               "the raw bytes handed back decode cleanly");
    TEST_CHECK(decoded.found == 1 && decoded.value.u8_val == 7, "the relayed value matches what the peer sent");
}

static void test_get_param_survives_a_leading_unrelated_frame(void)
{
    TEST_SECTION("safety_link_get_param -- an unrelated frame (a periodic STATUS/DIAG/POWER push) "
                 "dequeued ahead of our own PARAM reply must not end the wait early; the reply, which "
                 "genuinely has not arrived yet at that point, must still be picked up on a later drain "
                 "within the same call's budget. Reproduces the safety_drain_still_waiting() bug class "
                 "(safety_link.h) for STACK_MARGIN/PARAM, which had no want_*/got_* wiring.");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    fake_inbox_reset();
    s_stub_broadcast_send_succeeds = true;
    /* The reply is NOT pushed at send time -- it "arrives" only after the
     * call's first internal drain empties the queue and times out once,
     * exactly like the real bug this reproduces. */
    s_stub_broadcast_reply_push = false;
    s_stub_broadcast_advance_us = 500;

    s_stub_broadcast_leading_push = true;
    memset(&s_stub_broadcast_leading_msg, 0, sizeof(s_stub_broadcast_leading_msg));
    s_stub_broadcast_leading_msg.length = 1;
    s_stub_broadcast_leading_msg.payload[0] = SAFETY_CMD_GET_STATUS;

    memset(&s_fake_inbox_delayed_msg, 0, sizeof(s_fake_inbox_delayed_msg));
    s_fake_inbox_delayed_msg.length =
        make_param_frame(s_fake_inbox_delayed_msg.payload, /*param_id=*/0x0505, /*found=*/1,
                          KILNLINK_PARAM_TYPE_U8, (const uint8_t[]){ 9 }, 1);

    uint8_t out[KILNLINK_PARAM_MAX_LEN];
    size_t out_len = 0;
    esp_err_t err = safety_link_get_param(&link, /*param_id=*/0x0505, out, sizeof(out), &out_len);

    TEST_CHECK(err == ESP_OK, "a reply that arrives after a leading unrelated frame must still be "
                              "picked up within the call's own timeout budget, not dropped as ESP_ERR_TIMEOUT");
    kilnlink_param_t decoded;
    TEST_CHECK(kilnlink_param_decode(out, out_len, &decoded) == KILNLINK_PARAM_OK,
               "the delayed reply's raw bytes decode cleanly");
    TEST_CHECK(decoded.found == 1 && decoded.value.u8_val == 9, "the relayed value matches the delayed reply, "
                                                                 "not the leading unrelated frame");

    /* Leave global stub state clean for every test after this one -- same
     * "explicit per-test state, no leftover" convention this file's own
     * comments call out elsewhere (fake_inbox_reset()'s doc comment above). */
    s_stub_broadcast_leading_push = false;
    fake_inbox_reset();
}

// Negative-test companion for the loop fix itself (6bc4fc23's opus review,
// follow-up item 1): a genuine no-reply case must still report ESP_ERR_
// TIMEOUT once the loop's remaining budget is exhausted, not spin forever.
// Before the fake uart_protocol_receive() stub above was made to advance
// the fake clock on every empty poll, this test would hang: the call-site
// loop re-derives its remaining budget from hal_time_now_us(), which never
// advanced on an all-ESP_ERR_TIMEOUT stub, so remaining_ms never reached 0.
static void test_get_param_no_reply_reports_timeout(void)
{
    TEST_SECTION("safety_link_get_param -- a request that is sent but never answered still "
                 "reports ESP_ERR_TIMEOUT once the loop's budget is spent, rather than spinning "
                 "forever (the fake clock now advances on every empty uart_protocol_receive() poll)");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    fake_inbox_reset();
    fake_time_reset_all();
    s_stub_broadcast_send_succeeds = true;
    s_stub_broadcast_reply_push = false; // nothing ever lands in the inbox
    s_fake_inbox_advance_time_on_empty = true;

    uint8_t out[KILNLINK_PARAM_MAX_LEN];
    size_t out_len = 0;
    esp_err_t err = safety_link_get_param(&link, /*param_id=*/0x0505, out, sizeof(out), &out_len);

    TEST_CHECK(err == ESP_ERR_TIMEOUT, "no reply ever arrives -- the call reports a timeout, not a hang");

    fake_inbox_reset();
}

// Loop-fix coverage for safety_link_get_stack_margin(), mirroring test_get_
// param_survives_a_leading_unrelated_frame() above exactly: a periodic
// STATUS/DIAG/POWER push dequeued ahead of our own STACK_MARGIN reply must
// not end the wait early -- the reply, which genuinely has not arrived yet
// at that point, must still be picked up on a later drain within the same
// call's budget.
static void test_get_stack_margin_survives_a_leading_unrelated_frame(void)
{
    TEST_SECTION("safety_link_get_stack_margin -- an unrelated frame (a periodic STATUS/DIAG/POWER "
                 "push) dequeued ahead of our own STACK_MARGIN reply must not end the wait early; the "
                 "reply, which genuinely has not arrived yet at that point, must still be picked up on "
                 "a later drain within the same call's budget.");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    fake_inbox_reset();
    fake_time_reset_all();
    s_stub_broadcast_send_succeeds = true;
    /* The reply is NOT pushed at send time -- it "arrives" only after the
     * call's first internal drain empties the queue and times out once,
     * exactly like the real bug this reproduces. */
    s_stub_broadcast_reply_push = false;
    s_stub_broadcast_advance_us = 500;

    s_stub_broadcast_leading_push = true;
    memset(&s_stub_broadcast_leading_msg, 0, sizeof(s_stub_broadcast_leading_msg));
    s_stub_broadcast_leading_msg.length = 1;
    s_stub_broadcast_leading_msg.payload[0] = SAFETY_CMD_GET_STATUS;

    kilnlink_stack_margin_t margin_in;
    memset(&margin_in, 0, sizeof(margin_in));
    margin_in.rounds_completed = 3;
    margin_in.last_tick_ms = 12345;
    for (unsigned i = 0; i < KILNLINK_STACK_MARGIN_NUM_TASKS; i++) {
        margin_in.entries[i].task_id = (uint8_t)i;
        margin_in.entries[i].high_water_words = (uint16_t)(100 + i);
        margin_in.entries[i].stack_total_words = (uint16_t)(512 + i);
    }

    memset(&s_fake_inbox_delayed_msg, 0, sizeof(s_fake_inbox_delayed_msg));
    kilnlink_stack_margin_status_t enc_status = KILNLINK_STACK_MARGIN_OK;
    s_fake_inbox_delayed_msg.length =
        (uint16_t)kilnlink_stack_margin_encode(&margin_in, s_fake_inbox_delayed_msg.payload,
                                                sizeof(s_fake_inbox_delayed_msg.payload), &enc_status);
    TEST_CHECK(enc_status == KILNLINK_STACK_MARGIN_OK, "the delayed reply frame encodes cleanly");

    kilnlink_stack_margin_t out;
    memset(&out, 0, sizeof(out));
    esp_err_t err = safety_link_get_stack_margin(&link, &out);

    TEST_CHECK(err == ESP_OK, "a reply that arrives after a leading unrelated frame must still be "
                              "picked up within the call's own timeout budget, not dropped as ESP_ERR_TIMEOUT");
    TEST_CHECK(out.rounds_completed == 3 && out.last_tick_ms == 12345,
               "the decoded reply matches the delayed reply, not the leading unrelated frame");
    TEST_CHECK(out.entries[0].high_water_words == 100 && out.entries[8].high_water_words == 108,
               "per-task entries roundtrip through the delayed reply");

    /* Leave global stub state clean for every test after this one. */
    s_stub_broadcast_leading_push = false;
    fake_inbox_reset();
}

// --------------------------------------------------------------------------
// safety_reset_stale_peer_info_if_link_down() -- opus-review finding 1,
// "the boot_id evidence channel is single-shot and unrecoverable". Before
// this fix, peer_version_known/pico_boot_id_known/peer_build_known were set
// once by safety_apply_fw_version() and NEVER cleared, even once the link
// was later observed down -- so a lost boot-time FW_VERSION frame (or a
// Pico that rebooted while this side still held pre-drop state) left this
// side believing it already knew the peer's identity forever, and it never
// re-requested. The extracted function under test is exactly what the poll
// loop now calls every iteration; this file's own header comment lists the
// poll loop's timing as explicitly out of scope, but the pure decision this
// function makes does not need that loop running to be exercised.
//
// The stub xTaskGetTickCount() (App/test/stubs/freertos/task.h) always
// returns 0, so safety_elapsed_ms(since) computes as (0 - since) with
// unsigned wraparound: since=0 reads as elapsed=0 ("just received", link
// up); any nonzero `since` wraps to a huge elapsed value, comfortably past
// SAFETY_LINK_UP_PERIODS * the poll period, i.e. "link down". That is used
// deliberately below to drive link.cached_tick between the two states.
// --------------------------------------------------------------------------

static void test_stale_reset_leaves_flags_alone_while_link_is_up(void)
{
    TEST_SECTION("safety_reset_stale_peer_info_if_link_down -- while the link reads UP, "
                 "peer_version_known/pico_boot_id_known/peer_build_known are left untouched");

    SafetyLinkClass link = make_link();
    link.ever_received = true;
    link.cached_tick = 0; // see header comment above -- reads as age 0, link up
    link.peer_version_known = true;
    link.pico_boot_id_known = true;
    link.peer_build_known = true;

    safety_reset_stale_peer_info_if_link_down(&link);

    TEST_CHECK(link.peer_version_known == true, "peer_version_known untouched while link is up");
    TEST_CHECK(link.pico_boot_id_known == true, "pico_boot_id_known untouched while link is up");
    TEST_CHECK(link.peer_build_known == true, "peer_build_known untouched while link is up");
}

static void test_stale_reset_clears_flags_once_link_is_observed_down(void)
{
    TEST_SECTION("safety_reset_stale_peer_info_if_link_down -- the assertion that can fail: "
                 "once the link is observed down, all three 'known' latches from a PRIOR "
                 "connection are cleared, so the poll loop's own !peer_version_known branch "
                 "re-requests FW_VERSION instead of trusting stale pre-drop state forever");

    SafetyLinkClass link = make_link();
    link.ever_received = true;
    link.cached_tick = 1; // see header comment above -- wraps to a huge elapsed, link down
    link.peer_version_known = true;
    link.pico_boot_id_known = true;
    link.peer_build_known = true;
    link.pico_boot_id = 42; // a stale boot_id from before the link dropped

    safety_reset_stale_peer_info_if_link_down(&link);

    TEST_CHECK(link.peer_version_known == false,
               "peer_version_known cleared -- this is what makes the poll loop re-request FW_VERSION");
    TEST_CHECK(link.pico_boot_id_known == false,
               "pico_boot_id_known cleared -- a rollback's boot_id-watch baseline can no longer be "
               "compared against a boot_id from a connection that already ended");
    TEST_CHECK(link.peer_build_known == false,
               "peer_build_known cleared -- same reasoning for finding 2's build-identity evidence");
    // The cached boot_id VALUE itself is deliberately left alone (only the
    // "known" flag is cleared) -- there is no reason to zero it, and doing
    // so would be indistinguishable from a real boot_id of 0.
    TEST_CHECK(link.pico_boot_id == 42, "the stale cached boot_id value itself is untouched, only its "
                                         "'known' flag is -- nothing reads it while known is false");
}

static void test_stale_reset_slow_poll_one_missed_reply_keeps_boot_id(void)
{
    TEST_SECTION("safety_reset_stale_peer_info_if_link_down -- review LOW-5: with a 1000 ms poll period one "
                 "missed reply (age ~1600 ms, inside the 3*P up window) must NOT clear pico_boot_id_known");
    SafetyLinkClass link = make_link();
    link.ever_received = true;
    link.poll_period_ms = 1000u;
    link.cached_tick = (uint32_t)(0u - 1600u / portTICK_PERIOD_MS); // stub clock is 0: elapsed ~1600 ms
    link.peer_version_known = true;
    link.pico_boot_id_known = true;
    link.peer_build_known = true;
    TEST_CHECK(safety_age_ms_locked(&link) > 1500u && safety_age_ms_locked(&link) < 1700u, "setup: age ~1600 ms");
    safety_reset_stale_peer_info_if_link_down(&link);
    TEST_CHECK(link.pico_boot_id_known == true, "slow poll, link up: boot id kept");
    link.poll_period_ms = 500u;
    safety_reset_stale_peer_info_if_link_down(&link);
    TEST_CHECK(link.pico_boot_id_known == false, "500 ms poll, same age: link down, cleared");
}

static void test_stale_reset_never_received_is_also_down(void)
{
    TEST_SECTION("safety_reset_stale_peer_info_if_link_down -- a link that has NEVER received "
                 "anything (fresh boot, no GET_STATUS reply yet) is down too, and clears the "
                 "same three flags if they were somehow already set");

    SafetyLinkClass link = make_link();
    link.ever_received = false;
    link.peer_version_known = true;
    link.pico_boot_id_known = true;
    link.peer_build_known = true;

    safety_reset_stale_peer_info_if_link_down(&link);

    TEST_CHECK(link.peer_version_known == false, "never-received link -- cleared");
    TEST_CHECK(link.pico_boot_id_known == false, "never-received link -- cleared");
    TEST_CHECK(link.peer_build_known == false, "never-received link -- cleared");
}

// The full story finding 1 asks to be proven end-to-end: a lost boot
// FW_VERSION still yields a correct outcome after reconnect. Simulated here
// as three steps against the real functions under test (not the poll loop's
// timing, which this file's own header comment already says is out of
// scope): (1) a prior connection leaves the three flags known=true and a
// cached boot_id, (2) the link is observed down (the boot push was lost,
// or the Pico rebooted silently) and the reset function clears them, (3) a
// FRESH FW_VERSION frame arrives with a DIFFERENT boot_id, applied through
// the real safety_apply_fw_version() -- proving the flags are not just
// clearable but actually get re-populated with the NEW peer's identity,
// which is what lets a subsequent rollback attempt compare against the
// right baseline instead of a connection that already ended.
static void test_first_boot_id_after_esp_boot_is_not_a_reboot(void)
{
    TEST_SECTION("safety_apply_fw_version -- PF-01: the first boot id after an ESP boot is the starting value, "
                 "a later change is a reboot");
    SafetyLinkClass link = make_link();
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count;
    msg.length = set_fw_version_frame(msg.payload, false, NULL, 0, NULL, 0, 42, 0, 0);
    safety_apply_fw_version(&link, &msg);
    TEST_CHECK(link.cached.pico_reboot_seq == 0u, "MUST GO RED if the first boot id bumps pico_reboot_seq");
    TEST_CHECK(link.pico_boot_id_ever_seen, "the first boot id is recorded as seen");
    msg.length = set_fw_version_frame(msg.payload, false, NULL, 0, NULL, 0, 43, 0, 0);
    safety_apply_fw_version(&link, &msg);
    TEST_CHECK(link.cached.pico_reboot_seq == 1u, "a real boot id change after that still counts as a reboot");
}

static void test_link_blip_same_boot_id_is_not_a_reboot(void)
{
    TEST_SECTION("safety_apply_fw_version -- firing audit MED-4: a link blip (known flag cleared) followed by "
                 "the SAME boot_id is not a Pico reboot; a changed boot_id is");
    SafetyLinkClass link = make_link();
    uart_proto_message_t msg;
    uint8_t commit[3] = {1, 2, 3};
    uint8_t datetime[2] = {4, 5};
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    msg.length = set_fw_version_frame(msg.payload, false, commit, 3, datetime, 2, 42, 1, 0);
    safety_apply_fw_version(&link, &msg);
    uint32_t seq0 = link.cached.pico_reboot_seq;

    link.ever_received = true;
    link.cached_tick = 1; /* wraps to "down" */
    safety_reset_stale_peer_info_if_link_down(&link);
    TEST_CHECK(link.pico_boot_id_known == false, "setup: blip cleared the known flag");
    link.cached_tick = 0;
    safety_apply_fw_version(&link, &msg);
    TEST_CHECK(link.cached.pico_reboot_seq == seq0,
               "MUST GO RED if a same-boot_id relink after a blip bumps pico_reboot_seq");

    memset(&msg, 0, sizeof(msg));
    msg.length = set_fw_version_frame(msg.payload, false, commit, 3, datetime, 2, 43, 1, 0);
    safety_apply_fw_version(&link, &msg);
    TEST_CHECK(link.cached.pico_reboot_seq != seq0, "a changed boot_id is still a reboot");
}

static void test_stale_reset_then_reapply_recovers_after_reconnect(void)
{
    TEST_SECTION("safety_reset_stale_peer_info_if_link_down + safety_apply_fw_version -- a lost "
                 "boot FW_VERSION still yields a correct outcome after reconnect: the stale flags "
                 "are cleared, then a fresh frame repopulates them with the NEW peer's identity");

    SafetyLinkClass link = make_link();
    link.ever_received = true;
    link.cached_tick = 0;
    link.peer_version_known = true;
    link.pico_boot_id_known = true;
    link.pico_boot_id = 42; // stale, from the connection that just ended
    link.peer_build_known = true;

    // Step 1: the link is observed down (the sole boot-time FW_VERSION
    // burst was entirely lost, or arrived and this side dropped anyway).
    link.cached_tick = 1; // wraps to "down", see the section header comment above
    safety_reset_stale_peer_info_if_link_down(&link);
    TEST_CHECK(link.peer_version_known == false && link.pico_boot_id_known == false &&
                   link.peer_build_known == false,
               "step 1: all three cleared once the link is seen down");

    // Step 2: the link comes back and a NEW FW_VERSION frame (a different
    // boot_id -- e.g. the Pico actually did reboot) finally arrives and is
    // applied through the real decode path.
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    uint8_t commit[3] = {1, 2, 3};
    uint8_t datetime[2] = {4, 5};
    msg.length = set_fw_version_frame(msg.payload, /*dirty=*/false, commit, 3, datetime, 2,
                                       /*boot_id=*/99, /*config_version=*/1, /*config_crc=*/0);
    safety_apply_fw_version(&link, &msg);

    TEST_CHECK(link.peer_version_known == true, "step 2: peer_version_known repopulated by the fresh frame");
    TEST_CHECK(link.pico_boot_id_known == true, "step 2: pico_boot_id_known repopulated");
    TEST_CHECK(link.pico_boot_id == 99, "step 2: the NEW boot_id (99), not the stale 42, is now cached -- "
                                         "a rollback attempt from here compares against the right baseline");
    TEST_CHECK(link.peer_build_known == true, "step 2: peer_build_known repopulated too");
}

// --------------------------------------------------------------------------
// ROADMAP.md M15 TASK B3 -- synthetic-old-peer compatibility test. The
// prose judgement kilnlink_version.h's own comments re-argue at every bump
// ("does an old peer break loudly or silently?") is made build-checkable
// here: for every protocol version from KILNLINK_MIN_COMPATIBLE to the
// current KILNLINK_PROTOCOL_VERSION, this table enumerates which Pico->ESP
// frames a peer built at that version can actually send (derived from
// kilnlink_version.h's own per-bump history comments, cited per row below),
// and proves safety_drain_inbox_ex()'s real dispatch switch
// (safety_link_inbox.c) has an explicit case for every one of them -- a
// frame that would be silently dropped (payload[0] falls through to the
// switch's `default:` and increments stats.unmatched_cmd_count, see that
// branch's own comment) fails this test instead of merely reading as a
// hung link on the bench.
//
// Scope: this is the KilnFW (ESP) side ONLY -- the dispatch table that
// decides what happens to a frame the Pico sends. The mirror question (does
// SaftyFW's link_task.c dispatch have a case for every frame the ESP can
// send it) cannot be answered the same way from THIS tree: SaftyFW is a
// separate Pico-target firmware (firmware/SaftyFW), its link_task.c pulls
// in real RP2040 hardware/pico-sdk headers, and no host-test harness in
// this repo #includes it off-target the way test_safety_link_compile.c
// does for safety_link.c (see this file's own top-of-file header comment
// for the "compiles and links off-target" precedent this file follows --
// nothing equivalent has been built for the Pico side). Enumerating ITS
// dispatch table without linking real hardware code is therefore out of
// reach from here; closing that gap is a SaftyFW-side task, not this one.
//
// How each row was derived (kilnlink_version.h history, this file's own
// #include of kilnlink_version.h via safety_link.c above):
//   - GET_STATUS/FW_VERSION/UPDATE_STATUS/POWER/DIAG/TRIP_EVENT/CT_CAL/
//     CONFIG_PAGE/COMMIT_CONFIG_REJECTED all predate KILNLINK_MIN_COMPATIBLE
//     itself (7) -- none of their version-history entries describe them as
//     NEWLY introduced at 7 or later; the 6->7 bump only renumbered the
//     REQUEST ids (0x22/0x23/0x24, ESP->Pico, not part of this Pico->ESP
//     dispatch table) and left the reply ids (0x1A/0x1E/0x1F) unchanged,
//     and the 7->8 bump only added a bit WITHIN the existing 0x1F payload.
//     So every one of these is sendable by a peer at MIN_COMPATIBLE (7).
//   - ROLLBACK_RESULT (0x25): "8 -> 9 (2026-08-30): new Pico -> ESP frame,
//     SAFETY_CMD_ROLLBACK_RESULT (0x25) ... An ESP still on protocol 8 or
//     older simply never sees this frame" -- introduced at protocol 9,
//     gated by KILNLINK_ROLLBACK_RESULT_MIN_PROTOCOL (kilnlink_rollback_
//     result.h). KILNLINK_MIN_COMPATIBLE is explicitly NOT raised alongside
//     this bump (kilnlink_version.h: "NOT bumped alongside the 8 -> 9 step
//     above ... a peer built against 7 or 8 remains fully compatible"), so
//     a MIN_COMPATIBLE(7) peer genuinely may never send this frame -- this
//     is the one row where "gated above a version" has to hold.
//   - The 9 -> 10 bump (BORROWED status bytes) grew an EXISTING frame
//     (GET_STATUS) rather than introducing a new dispatched frame id, so it
//     adds no new row here -- safety_apply_status()'s own V1/V2/V3 length
//     handling (already covered by test_apply_status_v3_borrowed() above)
//     is the build-checkable half of THAT bump.
struct kilnlink_compat_frame {
    const char *name;
    uint8_t cmd;
    uint16_t min_version; /* first KILNLINK_PROTOCOL_VERSION this frame is sendable at */
    const char *citation;
};

static const struct kilnlink_compat_frame s_compat_frames[] = {
    {"GET_STATUS (Frame A)", SAFETY_CMD_GET_STATUS, 7, "predates MIN_COMPATIBLE=7"},
    {"FW_VERSION (Frame C)", SAFETY_CMD_FW_VERSION, 7, "predates MIN_COMPATIBLE=7"},
    {"UPDATE_STATUS", SAFETY_CMD_UPDATE_STATUS, 7, "predates MIN_COMPATIBLE=7"},
    {"POWER (Frame E)", SAFETY_CMD_POWER, 7, "predates MIN_COMPATIBLE=7"},
    {"DIAG (Frame B)", SAFETY_CMD_DIAG, 7, "predates MIN_COMPATIBLE=7"},
    {"TRIP_EVENT (Frame D)", SAFETY_CMD_TRIP_EVENT, 7, "predates MIN_COMPATIBLE=7"},
    {"CT_CAL reply (0x1A)", KILNLINK_CT_CAL_CMD, 7,
     "6->7: only the GET_* REQUEST id moved (0x22); the 0x1A reply id is unchanged"},
    {"CONFIG_PAGE reply (0x1F)", KILNLINK_CONFIG_PAGE_CMD, 7,
     "6->7: only the GET_* REQUEST id moved (0x24); the 0x1F reply id is unchanged "
     "(7->8 added the `set` bit inside the same 0x1F payload, no new id)"},
    {"COMMIT_CONFIG_REJECTED (0x20)", KILNLINK_COMMIT_CONFIG_REJECTED_CMD, 7, "predates MIN_COMPATIBLE=7"},
    {"ROLLBACK_RESULT (0x25)", KILNLINK_ROLLBACK_RESULT_CMD, KILNLINK_ROLLBACK_RESULT_MIN_PROTOCOL,
     "8->9: \"new Pico -> ESP frame, SAFETY_CMD_ROLLBACK_RESULT (0x25)\" -- "
     "KILNLINK_MIN_COMPATIBLE NOT raised alongside this bump"},
    {"STACK_MARGIN (0x2C)", KILNLINK_STACK_MARGIN_CMD, 13,
     "12->13: new Pico -> ESP frame, SAFETY_CMD_STACK_MARGIN (0x2C), reply to "
     "SAFETY_CMD_GET_STACK_MARGIN (0x2B) -- KILNLINK_MIN_COMPATIBLE NOT raised "
     "alongside this bump, a pre-13 Pico simply never sends 0x2C"},
    {"TEST_TRIP_RESULT (0x2F)", KILNLINK_TEST_TRIP_RESULT_CMD, 18,
     "17->18: new Pico -> ESP frame, reply to TEST_TRIP (0x2E); KILNLINK_MIN_COMPATIBLE NOT raised"},
};
#define COMPAT_FRAME_COUNT (sizeof(s_compat_frames) / sizeof(s_compat_frames[0]))

// Sends one frame with the given cmd byte through the REAL dispatch
// (safety_drain_inbox_ex(), safety_link_inbox.c) and returns true if it hit
// an explicit case (stats.unmatched_cmd_count did not move), false if it
// fell through to the switch's default: branch -- i.e. would be silently
// dropped on real hardware.
static bool compat_frame_has_dispatch_case(uint8_t cmd)
{
    SafetyLinkClass link = make_link();
    link.initialized = true;

    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    msg.payload[0] = cmd;
    msg.length = 1; // enough to enter the switch; decode success is not what this proves

    fake_inbox_reset();
    fake_inbox_push(&msg);

    uint32_t before = link.stats.unmatched_cmd_count;
    (void)safety_drain_inbox_ex(&link, 0, false, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    return link.stats.unmatched_cmd_count == before;
}

static void test_dispatch_has_a_case_for_every_frame_each_compatible_version_can_send(void)
{
    TEST_SECTION("safety_drain_inbox_ex dispatch -- every frame a peer at any version from "
                 "KILNLINK_MIN_COMPATIBLE to KILNLINK_PROTOCOL_VERSION can send has an explicit "
                 "dispatch case (positive direction: nothing a compatible peer sends is silently dropped)");

    for (uint16_t version = KILNLINK_MIN_COMPATIBLE; version <= KILNLINK_PROTOCOL_VERSION; version++) {
        for (size_t i = 0; i < COMPAT_FRAME_COUNT; i++) {
            const struct kilnlink_compat_frame *f = &s_compat_frames[i];
            if (version < f->min_version) {
                continue; // this peer version predates the frame -- covered by the reverse test below
            }
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "protocol %u peer can send %s (introduced at %u, %s) -- current dispatch must "
                     "have an explicit case for cmd 0x%02X",
                     (unsigned)version, f->name, (unsigned)f->min_version, f->citation, (unsigned)f->cmd);
            TEST_CHECK(compat_frame_has_dispatch_case(f->cmd), msg);
        }
    }
}

static void test_frames_gated_above_a_version_are_not_expected_from_that_peer(void)
{
    TEST_SECTION("reverse direction -- a frame gated to protocol >= min_version must NOT be "
                 "counted as something an older peer (below that gate) can send, even though "
                 "the current build's dispatch happens to have a case for it (additive-safe)");

    for (size_t i = 0; i < COMPAT_FRAME_COUNT; i++) {
        const struct kilnlink_compat_frame *f = &s_compat_frames[i];
        for (uint16_t version = KILNLINK_MIN_COMPATIBLE; version < f->min_version; version++) {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "protocol %u peer predates %s (introduced at %u, %s) -- must NOT be in that "
                     "version's expected-frame set",
                     (unsigned)version, f->name, (unsigned)f->min_version, f->citation);
            TEST_CHECK(version < f->min_version, msg); // table-construction tautology made explicit/checkable
        }
    }

    // The one real row this closes: ROLLBACK_RESULT's gate must sit STRICTLY
    // above KILNLINK_MIN_COMPATIBLE, or a "MIN_COMPATIBLE peer never sends
    // this" claim above would be false for the oldest peer this build still
    // accepts at all.
    TEST_CHECK(KILNLINK_ROLLBACK_RESULT_MIN_PROTOCOL > KILNLINK_MIN_COMPATIBLE,
               "ROLLBACK_RESULT's MIN_PROTOCOL gate (9) sits strictly above KILNLINK_MIN_COMPATIBLE (7) -- "
               "the oldest peer this build still talks to is never expected to send it");
}

// ---------------------------------------------------------------------
// ROADMAP.md (2026-09-04) -- "Link-loss heating block not bypassed during a
// Pico update". These call the REAL, compiled relay_authority_on_blocked()
// against a REAL SafetyLinkClass whose fault_sources this test drives
// through safety_link.c's own public safety_link_set_fault_source()/
// safety_link_set_update_in_progress() setters -- not a re-implementation of
// either function's rule (this repo has shipped that mistake before; see
// the durable memory's negative-test-every-check note). The property:
// update_in_progress_quiet (safety_link.h's own doc comment on that field)
// is documented to affect ONLY which log line safety_update_health() emits
// for an already-down link, never fault_sources itself -- these tests pin
// that in the one place that actually decides whether a relay may turn ON.

static void test_update_in_progress_does_not_relax_link_loss_block(void)
{
    TEST_SECTION("relay_authority_on_blocked() -- a link-loss fault stays blocked "
                 "while a Pico update is in progress (ROADMAP.md 2026-09-04): "
                 "safety_link_set_update_in_progress() must not relax it");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    // No fault yet, no update in progress: heat is not blocked by this path.
    uint32_t sources = 0xFFFFFFFFu; // poisoned, so a no-op setter is visible below
    TEST_CHECK(relay_authority_on_blocked(&link, &sources) == false,
               "sanity: a freshly-initialized link with no asserted fault source is not blocked");
    TEST_CHECK(sources == 0u, "out_sources reads back 0 when nothing is asserted");

    // Simulate link loss the same way safety_update_health() actually does
    // on a real stale link: assert SAFETY_FAULT_SRC_SAFETY_LINK through the
    // real public setter, not by poking link.fault_sources directly.
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_SAFETY_LINK, true) == ESP_OK,
               "asserting the link-loss fault source succeeds");
    TEST_CHECK(relay_authority_on_blocked(&link, NULL) == true,
               "link-loss fault source alone already blocks relay-ON, before any update starts");

    // This is the exact call ota_pico_relay.c's relay task makes right
    // before the link legitimately goes quiet for a Pico update.
    TEST_CHECK(safety_link_set_update_in_progress(&link, true) == ESP_OK,
               "safety_link_set_update_in_progress(true) succeeds");

    uint32_t sources_during_update = 0;
    TEST_CHECK(relay_authority_on_blocked(&link, &sources_during_update) == true,
               "REGRESSION PIN: a link-loss fault STILL blocks relay-ON while an update is "
               "in progress -- an update must never become a path that relaxes the link-loss "
               "heating block");
    TEST_CHECK((sources_during_update & SAFETY_FAULT_SRC_SAFETY_LINK) != 0u,
               "the fault-source bitmask itself is untouched by update_in_progress -- "
               "update_in_progress_quiet is documented to affect log text only");
    TEST_CHECK(safety_link_get_fault_sources(&link) == SAFETY_FAULT_SRC_SAFETY_LINK,
               "safety_link_get_fault_sources() reports exactly the same fault source "
               "during the update as it did before -- set_update_in_progress changed nothing here");

    // Ending the update (the relay task's `done:` label, success or
    // failure alike) must not silently clear the still-asserted fault
    // either -- only an actual link recovery should do that.
    TEST_CHECK(safety_link_set_update_in_progress(&link, false) == ESP_OK,
               "safety_link_set_update_in_progress(false) succeeds");
    TEST_CHECK(relay_authority_on_blocked(&link, NULL) == true,
               "still blocked after the update ends -- the underlying fault was never actually "
               "cleared, only the update flag was");
}

static void test_link_loss_during_update_denies_heat_end_to_end(void)
{
    TEST_SECTION("relay_authority_on_blocked() -- a link that goes stale WHILE an update is "
                 "already in progress is denied heat exactly the same as any other link-loss, "
                 "not treated specially because an update happens to be running");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    // Update starts on a healthy link: not blocked yet.
    TEST_CHECK(safety_link_set_update_in_progress(&link, true) == ESP_OK, "update begins");
    TEST_CHECK(relay_authority_on_blocked(&link, NULL) == false,
               "update-in-progress alone, with no fault asserted, does not spuriously block "
               "heat -- this flag really is inert outside the fault-source path");

    // The link then genuinely goes stale mid-update (UPDATE_PROTOCOL.md's
    // "the Pico update deliberately trips the liveness rule").
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_SAFETY_LINK, true) == ESP_OK,
               "link-loss fault asserts mid-update");
    uint32_t sources = 0;
    TEST_CHECK(relay_authority_on_blocked(&link, &sources) == true,
               "heat is denied the moment the link goes stale, update in progress or not");
    TEST_CHECK(sources == SAFETY_FAULT_SRC_SAFETY_LINK,
               "the reported source is exactly the link-loss bit, not something update-specific");
}

// --------------------------------------------------------------------------
// HW_ABSTRACTION.md "Still open", 2026-09-06: link_reply_us. safety_exchange()
// (safety_link_inbox.c) now times the request/reply exchange itself with
// hal_time_now_us() -- these tests are the first coverage of that function's
// blocking path at all (this file's own header comment used to list it as
// explicitly out of scope; the controllable uart_protocol_send_broadcast/
// uart_protocol_receive stubs above make it reachable now). Uses fake_time.c
// (App/test's existing hal_time.h host fake) as the clock; per that header's
// own "must not reintroduce the idealized-input bug class" contract, the two
// advances below are deliberately non-round (3001us, 987us), not 1000/2000.
// --------------------------------------------------------------------------

static void reset_link_reply_us_test_state(void)
{
    fake_inbox_reset();
    fake_time_reset_all();
    s_stub_broadcast_send_succeeds = false;
    s_stub_broadcast_reply_push = false;
    s_stub_broadcast_advance_us = 0;
}

static void set_stub_status_reply(void)
{
    memset(&s_stub_broadcast_reply_msg, 0, sizeof(s_stub_broadcast_reply_msg));
    set_status_frame(s_stub_broadcast_reply_msg.payload, (uint8_t)SAFETY_FLAG_TEMP_VALID,
                      123.5f, 24.0f, 0, 1.0f, 2.0f, 3.0f);
    s_stub_broadcast_reply_msg.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
}

static void test_link_reply_us_records_a_matched_exchange(void)
{
    TEST_SECTION("safety_exchange() -- link_reply_us records count/last/min/max/mean across "
                 "two real request/reply round trips, timed on the fake clock");

    reset_link_reply_us_test_state();
    SafetyLinkClass link = make_link();
    link.initialized = true;
    // make_link() is a bare memset(0), not full safety_link_start() bring-up
    // -- real bring-up seeds this to UINT32_MAX (safety_link.c) specifically
    // so the first real sample can ever beat it; without this line here a
    // memset-0 min would never update (elapsed < 0 is never true).
    link.stats.link_reply_us_min = UINT32_MAX;

    s_stub_broadcast_send_succeeds = true;
    s_stub_broadcast_reply_push = true;
    set_stub_status_reply();
    s_stub_broadcast_advance_us = 3001; // first round trip: 3001us

    const uint8_t request[] = { SAFETY_CMD_GET_STATUS };
    esp_err_t err = safety_exchange(&link, request, sizeof(request), true);

    TEST_CHECK(err == ESP_OK, "first exchange succeeds -- the reply was pushed and matched");
    TEST_CHECK(link.stats.link_reply_us_count == 1, "one matched exchange counted");
    TEST_CHECK(link.stats.link_reply_us_last == 3001, "last == the exact simulated round trip");
    TEST_CHECK(link.stats.link_reply_us_min == 3001, "min == the only sample so far");
    TEST_CHECK(link.stats.link_reply_us_max == 3001, "max == the only sample so far");
    TEST_CHECK(link.stats.link_reply_us_mean == 3001, "mean == the only sample so far");
    TEST_CHECK(link.stats.timeouts == 0, "a matched reply is not counted as a timeout");

    // Second round trip, a different (non-round) duration -- proves min/max/
    // mean are tracked across calls, not just latched from the first one.
    set_stub_status_reply();
    s_stub_broadcast_advance_us = 987;
    err = safety_exchange(&link, request, sizeof(request), true);

    TEST_CHECK(err == ESP_OK, "second exchange also succeeds");
    TEST_CHECK(link.stats.link_reply_us_count == 2, "two matched exchanges counted");
    TEST_CHECK(link.stats.link_reply_us_last == 987, "last updates to the second, faster reply");
    TEST_CHECK(link.stats.link_reply_us_min == 987, "min drops to the faster of the two");
    TEST_CHECK(link.stats.link_reply_us_max == 3001, "max stays at the slower of the two");
    TEST_CHECK(link.stats.link_reply_us_mean == (3001 + 987) / 2,
               "mean is the running average of both samples, not just the latest");
}

// Negative-test companion (project convention: prove a check CAN fail, not
// just that it passes on the happy path -- feedback_negative_test_every_
// check.md). This exercises the real "no matching reply" path -- the
// request is sent successfully but nothing answers -- and pins that
// link_reply_us must NOT advance in that case (the exchange has nothing to
// time).
//
// UPDATED 2026-09-10 (finding 5, the follow-up opus review on docs/audits/
// safety_link_get_status_timeout_counter_2026-09-10.md): this test used to
// also pin that a miss advances `stats.timeouts` by 1 directly from
// safety_exchange(). That is no longer true, deliberately -- stats.timeouts
// is now written exclusively by safety_poll_task()'s per-iteration push-gap
// check (safety_link_poll.c), which this file's own header comment
// documents as out of scope (it needs the real FreeRTOS-timed loop, not
// just this one safety_exchange() call). safety_exchange() itself no longer
// touches stats.timeouts at all -- see that field's own doc comment
// (safety_link.h) and safety_exchange()'s implementation (safety_link_
// inbox.c) for why.
static void test_link_reply_us_not_recorded_when_nothing_answers(void)
{
    TEST_SECTION("safety_exchange() -- REGRESSION PIN: a request that is sent but never "
                 "answered must NOT advance link_reply_us (there is no reply to time), and "
                 "must NOT touch stats.timeouts either (that counter moved to safety_poll_task())");

    reset_link_reply_us_test_state();
    SafetyLinkClass link = make_link();
    link.initialized = true;

    s_stub_broadcast_send_succeeds = true;
    s_stub_broadcast_reply_push = false; // nothing lands in the inbox -- fake_inbox stays empty

    const uint8_t request[] = { SAFETY_CMD_GET_STATUS };
    esp_err_t err = safety_exchange(&link, request, sizeof(request), true);

    TEST_CHECK(err == ESP_ERR_TIMEOUT, "no reply arrives -- the exchange reports a timeout");
    TEST_CHECK(link.stats.link_reply_us_count == 0,
               "link_reply_us_count is untouched -- no matched reply to time");
    TEST_CHECK(link.stats.link_reply_us_last == 0, "last is untouched (still its zeroed initial value)");
    TEST_CHECK(link.stats.timeouts == 0,
               "safety_exchange() no longer increments timeouts at all -- that accounting "
               "moved to safety_poll_task()'s elapsed-time push-gap check");
}

// --------------------------------------------------------------------------
// 2026-09-27 (starved-ack fix): SAFETY_FAULT_MIN_HOLD_MS (safety_link.h) --
// a fault source that has been asserted must stay asserted for at least this
// long before a deassert request may actually release it, so a fast ack from
// KilnFW (escalate_guard_trip() -> profile_executor_halt() -> clear_this_
// runs_faults(), all in the same task, milliseconds apart) cannot starve the
// RP2040 safety processor's own SAFTYFW_MAIN_FAULT_DEBOUNCE_MS-based S6a
// latch. Uses fake_time.h (hal_time_now_ms()'s host fake), not the FreeRTOS
// tick stub -- this file's own header comment documents xTaskGetTickCount()
// as frozen at 0 in this build, which would make any tick-based elapsed-time
// assertion vacuously true. Advances are deliberately non-round (299ms,
// 301ms rather than 300ms flat) per fake_time.h's own "must not reintroduce
// the idealized-input bug class" contract, except where the test is
// specifically pinning the exact boundary.
// --------------------------------------------------------------------------

static void reset_fault_hold_test_state(void)
{
    fake_time_reset_all();
}

static void test_fault_hold_immediate_deassert_stays_high_until_hold_elapses(void)
{
    TEST_SECTION("SAFETY_FAULT_MIN_HOLD_MS -- assert then immediate deassert: the line "
                 "stays high (fault_sources still set) until the hold time elapses");

    reset_fault_hold_test_state();
    SafetyLinkClass link = make_link();
    link.initialized = true;
    // Drive a real (fake) output pin so the checks below pin the PHYSICAL
    // line level safety_apply_fault_locked() writes, not only the mask.
    fake_gpio_reset();
    link.fault_io = 6;
    TEST_CHECK(hal_gpio_init_out(link.fault_io, false) == HAL_OK, "fault pin init");

    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_APP, true) == ESP_OK,
               "assert succeeds");
    TEST_CHECK(link.fault_sources == SAFETY_FAULT_SRC_APP, "line is asserted");
    TEST_CHECK(fake_gpio_current_level(link.fault_io), "physical fault pin driven high");

    // Immediate deassert request, same instant (0ms elapsed) -- must be
    // deferred, not applied, per the whole point of this fix.
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_APP, false) == ESP_OK,
               "deassert request itself still returns ESP_OK -- it is accepted, just deferred");
    TEST_CHECK(link.fault_sources == SAFETY_FAULT_SRC_APP,
               "REGRESSION PIN: the line stays asserted immediately after a fast deassert -- "
               "this is the exact starved-ack scenario the fix exists for");
    TEST_CHECK((link.fault_pending_deassert_mask & SAFETY_FAULT_SRC_APP) != 0u,
               "the bit is parked pending, not silently dropped");
    TEST_CHECK(fake_gpio_current_level(link.fault_io),
               "REGRESSION PIN: physical fault pin still high after the fast deassert");

    // The poll-tick servicer must not release it early either.
    fake_time_advance_ms(299); // non-round, just under the 300ms hold
    safety_link_service_pending_fault_deassert(&link);
    TEST_CHECK(link.fault_sources == SAFETY_FAULT_SRC_APP,
               "still asserted 299ms in -- one ms short of the 300ms minimum hold");

    // Cross the threshold; the servicer (the poll tick, not the original
    // caller) is what actually releases it.
    fake_time_advance_ms(2); // now 301ms since the original assert
    safety_link_service_pending_fault_deassert(&link);
    TEST_CHECK(link.fault_sources == 0u,
               "released once the hold time has elapsed, via the poll-tick servicer");
    TEST_CHECK(link.fault_pending_deassert_mask == 0u, "pending mask cleared along with it");
    TEST_CHECK(!fake_gpio_current_level(link.fault_io),
               "physical fault pin released low by the servicer");
}

static void test_fault_hold_reassert_during_hold_cancels_pending_deassert(void)
{
    TEST_SECTION("SAFETY_FAULT_MIN_HOLD_MS -- a re-assert during the hold window cancels "
                 "the pending deassert and keeps the line high");

    reset_fault_hold_test_state();
    SafetyLinkClass link = make_link();
    link.initialized = true;

    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_APP, true) == ESP_OK,
               "assert succeeds");
    fake_time_advance_ms(37); // non-round, well inside the hold window
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_APP, false) == ESP_OK,
               "deassert request deferred");
    TEST_CHECK((link.fault_pending_deassert_mask & SAFETY_FAULT_SRC_APP) != 0u,
               "pending, as expected");

    // Re-assert before the hold elapses: must cancel the pending release.
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_APP, true) == ESP_OK,
               "re-assert succeeds");
    TEST_CHECK(link.fault_sources == SAFETY_FAULT_SRC_APP, "still asserted");
    TEST_CHECK((link.fault_pending_deassert_mask & SAFETY_FAULT_SRC_APP) == 0u,
               "REGRESSION PIN: the re-assert cancels the pending deassert -- it must not "
               "still fire later just because it was queued before the re-assert");

    // Even well past the ORIGINAL assert's hold time, the line must stay up,
    // since the servicer has nothing pending to act on any more.
    fake_time_advance_ms(500);
    safety_link_service_pending_fault_deassert(&link);
    TEST_CHECK(link.fault_sources == SAFETY_FAULT_SRC_APP,
               "still asserted long after the original hold window -- the cancelled deassert "
               "never comes back on its own");
}

static void test_fault_hold_deassert_after_hold_elapsed_is_immediate(void)
{
    TEST_SECTION("SAFETY_FAULT_MIN_HOLD_MS -- a deassert requested AFTER the hold time has "
                 "already elapsed is applied immediately, with no deferral at all");

    reset_fault_hold_test_state();
    SafetyLinkClass link = make_link();
    link.initialized = true;

    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_APP, true) == ESP_OK,
               "assert succeeds");
    fake_time_advance_ms(613); // non-round, well past the 300ms hold

    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_APP, false) == ESP_OK,
               "deassert succeeds");
    TEST_CHECK(link.fault_sources == 0u,
               "released immediately -- the hold time had already elapsed, so there is nothing "
               "to defer");
    TEST_CHECK(link.fault_pending_deassert_mask == 0u,
               "nothing was ever parked pending for this bit");
}

static void test_fault_hold_is_independent_per_bit(void)
{
    TEST_SECTION("SAFETY_FAULT_MIN_HOLD_MS -- one source's hold timer does not affect "
                 "another source's own independent hold");

    reset_fault_hold_test_state();
    SafetyLinkClass link = make_link();
    link.initialized = true;

    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_APP, true) == ESP_OK,
               "APP source asserts");
    fake_time_advance_ms(250); // non-round; APP is now 250ms into its hold
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_MANUAL, true) == ESP_OK,
               "MANUAL source asserts later -- its own hold starts from here, not from APP's");

    // Deassert both now: APP has not yet held 300ms (only 250ms), MANUAL has
    // held 0ms -- both must defer.
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_APP | SAFETY_FAULT_SRC_MANUAL,
                                             false) == ESP_OK,
               "combined deassert request accepted");
    TEST_CHECK(link.fault_sources == (SAFETY_FAULT_SRC_APP | SAFETY_FAULT_SRC_MANUAL),
               "both still asserted -- neither has held long enough yet");

    // Advance so APP crosses 300ms total (250 + 51 = 301) but MANUAL has only
    // been waiting 51ms of its own, independent hold.
    fake_time_advance_ms(51);
    safety_link_service_pending_fault_deassert(&link);
    TEST_CHECK((link.fault_sources & SAFETY_FAULT_SRC_APP) == 0u,
               "APP releases once ITS OWN 300ms hold (from its own assert time) elapses");
    TEST_CHECK((link.fault_sources & SAFETY_FAULT_SRC_MANUAL) != 0u,
               "MANUAL stays asserted -- its own hold, timed from its own later assert, has not "
               "elapsed yet, and APP's timer must not have been used for it");
}

// Negative-test companion, finding 4 (same follow-up review): an earlier
// version of this fix gated safety_exchange()'s returned `err` on safety_
// link_up_locked(), so a miss on a link that still read "up" by that ~1500 ms
// age check returned ESP_OK -- silently laundering safety_link_ping() into a
// restatement of the age check it exists to independently corroborate. This
// pins the fix: even with the link reading UP (ever_received=true,
// cached_tick=0 -- see this file's own "xTaskGetTickCount() always returns 0"
// header comment a few tests up), a miss must still report ESP_ERR_TIMEOUT.
// Manually confirmed this test fails if the miss branch is changed back to
// `if (!safety_link_up_locked(link)) { err = ESP_ERR_TIMEOUT; }`.
static void test_exchange_timeout_is_reported_even_when_link_reads_up(void)
{
    TEST_SECTION("safety_exchange() -- REGRESSION PIN (finding 4): a miss reports "
                 "ESP_ERR_TIMEOUT even when safety_link_up_locked() would say the link is up -- "
                 "safety_link_ping() must stay independent evidence, not a restatement of the age check");

    reset_link_reply_us_test_state();
    SafetyLinkClass link = make_link();
    link.initialized = true;
    link.ever_received = true;
    link.cached_tick = 0; // reads as age 0 under the stub tick clock -- link reads UP
    link.poll_period_ms = 500;

    TEST_CHECK(safety_link_up_locked(&link) == true,
               "sanity check: this link genuinely reads up by the age-based liveness check");

    s_stub_broadcast_send_succeeds = true;
    s_stub_broadcast_reply_push = false; // nothing lands in the inbox this exchange

    const uint8_t request[] = { SAFETY_CMD_GET_STATUS };
    esp_err_t err = safety_exchange(&link, request, sizeof(request), true);

    TEST_CHECK(err == ESP_ERR_TIMEOUT,
               "a miss is reported as a timeout regardless of the link's age-based liveness state");
}

// HIGH 1 of the adversarial review of 60d6552f: the deferred Pico-half
// recapture must not be able to stall the safety-link heartbeat.
//
// safety_poll_task is the SOLE sender of the ESP->Pico GET_STATUS heartbeat
// (safety_poll_task()'s "DO NOT DELETE THIS SEND" comment), and
// safety_poll_service_pico_half_recapture() is called immediately before that
// send. Whatever time the service call consumes is time the heartbeat is
// late. The Pico's S6b LINK_DEAD guard fires at link_timeout_s, 10.0 s by
// default, so any recapture path that can hold this task for longer than that
// can spuriously trip a firing.
//
// The stubs at the top of this file model a pathologically slow flash job
// (STUB_SLOW_FLASH_JOB_US, ~11.99 s of fake time) rather than waiting on a
// real NVS write. On the parent commit the service call dispatched with
// uart_bridge_ext_run_on_flash_worker_timeout() and AWAITED the job -- the
// 50 ms cap there bounds only acquiring the worker, never the job itself --
// so the whole 11.99 s landed on this task and the first check below fails.
// With the non-blocking post it lands on bx_flash_worker instead.
#define SAFETY_LINK_DEAD_BUDGET_US 10000000ull

static void test_recapture_cannot_stall_the_heartbeat_task(void)
{
    TEST_SECTION("safety_poll: deferred recapture must not stall the S6b heartbeat (HIGH 1)");

    fake_time_reset_all();
    s_stub_recapture_pending = true;
    s_stub_autosave_calls = 0;
    s_stub_posted_fn = NULL;

    uint64_t before = fake_time_now_us();
    safety_poll_service_pico_half_recapture();
    uint64_t elapsed = fake_time_now_us() - before;

    TEST_CHECK(elapsed < SAFETY_LINK_DEAD_BUDGET_US,
               "servicing the deferred Pico-half recapture must not hold safety_poll_task for "
               "anything approaching link_timeout_s (10.0 s) -- this task is the only sender of "
               "the GET_STATUS heartbeat, and the send is the very next thing it does, so time "
               "spent here is heartbeat latency and trips S6b LINK_DEAD");
    TEST_CHECK(elapsed == 0,
               "the recapture dispatch must be genuinely fire-and-forget: the poll task must pay "
               "NO part of the flash job's duration, not merely less than the S6b budget");
    TEST_CHECK(s_stub_autosave_calls == 0,
               "the autosave must NOT have run on safety_poll_task -- it is an NVS write, and this "
               "task's 8192 B stack is PSRAM-backed (PSRAM stack + NVS = panic)");

    // The work is deferred, not dropped: the worker runs it on its own time.
    TEST_CHECK(s_stub_posted_fn != NULL,
               "the recapture job must have been posted to the flash worker, not silently skipped");
    stub_run_posted_job_as_the_worker_would();
    TEST_CHECK(s_stub_autosave_calls == 1,
               "the posted job still performs exactly one recapture autosave, on the flash worker's "
               "own internal-SRAM stack");
    TEST_CHECK(g_stub_autosave_dispatcher == NULL,
               "the POSTED recapture job must pass a NULL dispatcher identity: it is posted through "
               "the no-arg uart_bridge_ext_post_on_flash_worker() path, so it is by construction "
               "not the task that set an autosave target override -- passing any non-NULL handle "
               "here could steer this unrelated autosave into an in-flight import's incoming slot");

    s_stub_recapture_pending = false;
}

// Second-review MEDIUM: no recapture job may be posted while the safety
// config cache has never been fetched (it would re-defer and write NVS every
// 5 s forever); one is posted once has_data becomes true.
static void test_recapture_not_posted_while_cache_unfetched(void)
{
    TEST_SECTION("safety_poll: no recapture job while safety_cfg_store has no data");

    fake_time_reset_all();
    s_stub_recapture_pending = true;
    s_stub_cfg_store_has_data = false;
    s_stub_autosave_calls = 0;
    s_stub_posted_fn = NULL;

    for (int i = 0; i < 4; i++) {
        s_fake_tick_count += 6000u; /* 1 tick = 1 ms; past the 5 s throttle */
        safety_poll_service_pico_half_recapture();
        TEST_CHECK(s_stub_posted_fn == NULL,
                   "no autosave job may be posted while has_data is false");
    }

    s_stub_cfg_store_has_data = true;
    s_fake_tick_count += 6000u; /* 1 tick = 1 ms; past the 5 s throttle */
    safety_poll_service_pico_half_recapture();
    TEST_CHECK(s_stub_posted_fn != NULL,
               "the recapture job must be posted once has_data becomes true");
    stub_run_posted_job_as_the_worker_would();
    TEST_CHECK(s_stub_autosave_calls == 1, "exactly one autosave runs after has_data");

    s_stub_recapture_pending = false;
    s_fake_tick_count = 0;
}

// KCFG-STALE: a refresh owed by an ESP-sanctioned commit is posted and performed even while the standing
// divergence is latched (it is what caused it); a bare standing divergence with no refresh owed still is not.
static void test_refresh_owed_posts_despite_standing_divergence(void)
{
    TEST_SECTION("safety_poll: KCFG-STALE refresh runs through the confirmed (gate-bypassing) recapture");
    fake_time_reset_all();
    s_stub_standing_diverged_latched = true;
    s_stub_cfg_store_has_data = true;
    s_stub_recapture_pending = false;
    s_stub_refresh_owed = false;
    s_stub_posted_fn = NULL;
    s_stub_autosave_calls = 0;
    s_stub_refresh_service_calls = 0;

    s_fake_tick_count += 6000u;
    safety_poll_service_pico_half_recapture();
    TEST_CHECK(s_stub_posted_fn == NULL, "standing divergence with nothing owed posts nothing");

    s_stub_refresh_owed = true;
    s_fake_tick_count += 6000u;
    safety_poll_service_pico_half_recapture();
    TEST_CHECK(s_stub_posted_fn != NULL, "an owed refresh posts a job despite the latched divergence");
    stub_run_posted_job_as_the_worker_would();
    TEST_CHECK(s_stub_refresh_service_calls == 1, "the job uses the selective refresh service");
    TEST_CHECK(s_stub_autosave_calls == 0, "and not the divergence-gated autosave");

    // FWSLOT-L1: an owed refresh is serviced on the very NEXT tick (~0.5 s later), not after the 5 s housekeeping interval.
    s_stub_refresh_owed = true;
    s_stub_posted_fn = NULL;
    s_fake_tick_count += 500u;
    safety_poll_service_pico_half_recapture();
    TEST_CHECK(s_stub_posted_fn != NULL, "an owed refresh is posted again within one poll tick, not after 5 s");
    stub_run_posted_job_as_the_worker_would();
    // After a failed refresh save the 5 s interval applies again (so the 5-failure give-up spans ~25 s).
    s_stub_refresh_owed = true;
    s_stub_refresh_failed = true;
    s_stub_posted_fn = NULL;
    s_fake_tick_count += 500u;
    safety_poll_service_pico_half_recapture();
    TEST_CHECK(s_stub_posted_fn == NULL, "owed but already failed once: the 5 s interval throttles the retry");
    s_fake_tick_count += 6000u;
    safety_poll_service_pico_half_recapture();
    TEST_CHECK(s_stub_posted_fn != NULL, "...and it retries once the interval has passed");
    stub_run_posted_job_as_the_worker_would();
    s_stub_refresh_failed = false;
    // ...whereas with nothing owed the 5 s throttle still applies.
    s_stub_refresh_owed = false;
    s_stub_recapture_pending = true;
    s_stub_standing_diverged_latched = false;
    s_stub_posted_fn = NULL;
    s_fake_tick_count += 500u;
    safety_poll_service_pico_half_recapture();
    TEST_CHECK(s_stub_posted_fn == NULL, "nothing owed: the 5 s interval still throttles the normal recapture");
    s_stub_recapture_pending = false;
    s_stub_standing_diverged_latched = true;

    // KCFG-STALE: a backup restore in flight holds the refresh off (it stays pending)
    s_stub_refresh_owed = true;
    s_stub_restore_in_flight = true;
    s_stub_posted_fn = NULL;
    s_fake_tick_count += 6000u;
    safety_poll_service_pico_half_recapture();
    TEST_CHECK(s_stub_posted_fn == NULL, "restore in flight: no job posted");
    TEST_CHECK(s_stub_refresh_owed, "restore in flight: the refresh stays pending");
    s_stub_restore_in_flight = false;
    s_stub_refresh_owed = false;
    s_stub_standing_diverged_latched = false;
    s_fake_tick_count = 0;
}

// --------------------------------------------------------------------------
// 2026-09-24 fault-edge instrumentation (safety_link.h's safety_fault_edge_t
// comment): the ring/counters that let a latched S6a mainFault be traced
// back to which ESP source flipped, and when, after the fact. These drive
// the real, compiled safety_link_set_fault_source()/safety_link_get_fault_
// edges() -- not a re-implementation of the ring logic.
// --------------------------------------------------------------------------

static void test_fault_edge_records_a_single_transition(void)
{
    TEST_SECTION("safety_link_get_fault_edges -- one assert then one clear records two edges");

    fake_time_reset_all();
    SafetyLinkClass link = make_link();
    link.initialized = true;

    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_THERMO, true) == ESP_OK,
               "asserting THERMO succeeds");
    // 2026-09-27 (SAFETY_FAULT_MIN_HOLD_MS): this test is exercising the
    // fault-edge ring/counters, not the hold-time deferral (covered by its
    // own tests above) -- advance well past the hold so this clear is
    // recorded as an immediate edge, same as before that fix.
    fake_time_advance_ms(301);
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_THERMO, false) == ESP_OK,
               "clearing THERMO succeeds");

    safety_fault_edge_snapshot_t snap;
    TEST_CHECK(safety_link_get_fault_edges(&link, &snap) == ESP_OK, "get_fault_edges succeeds");
    TEST_CHECK(snap.count == 2, "exactly two transitions recorded");
    TEST_CHECK(snap.total_recorded == 2, "total_recorded matches count when the ring has not wrapped");

    TEST_CHECK(snap.entries[0].source_mask_before == 0u, "edge 0 before == 0");
    TEST_CHECK(snap.entries[0].source_mask_after == SAFETY_FAULT_SRC_THERMO, "edge 0 after == THERMO");
    TEST_CHECK(snap.entries[0].first_set_bit == 2u,
               "edge 0's first_set_bit is bit index 2 (SAFETY_FAULT_SRC_THERMO == 0x04)");

    TEST_CHECK(snap.entries[1].source_mask_before == SAFETY_FAULT_SRC_THERMO, "edge 1 before == THERMO");
    TEST_CHECK(snap.entries[1].source_mask_after == 0u, "edge 1 after == 0");
    TEST_CHECK(snap.entries[1].first_set_bit == 0xFFu,
               "edge 1 is a pure clear -- first_set_bit reports 0xFF, not a stale bit index");

    TEST_CHECK(snap.counts.rising_count[2] == 1, "THERMO's rising-edge counter is 1 (one assert only)");
    TEST_CHECK(snap.counts.last_rising_valid[2] == true, "THERMO's last-rising timestamp is now valid");
    TEST_CHECK(snap.counts.rising_count[0] == 0, "an untouched source's rising counter stays 0");
    TEST_CHECK(snap.counts.last_rising_valid[0] == false,
               "an untouched source's last-rising-valid flag stays false");
}

static void test_fault_edge_no_op_set_does_not_record(void)
{
    TEST_SECTION("safety_link_get_fault_edges -- a no-op set (already at that state) records nothing");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_APP, false) == ESP_OK,
               "clearing an already-clear source succeeds (it's a no-op, not an error)");

    safety_fault_edge_snapshot_t snap;
    TEST_CHECK(safety_link_get_fault_edges(&link, &snap) == ESP_OK, "get_fault_edges succeeds");
    TEST_CHECK(snap.count == 0, "no transition recorded for a mask that did not actually change");
    TEST_CHECK(snap.total_recorded == 0, "total_recorded agrees");
}

static void test_fault_edge_multi_bit_assert_reports_lowest_first_set_bit(void)
{
    TEST_SECTION("safety_link_get_fault_edges -- asserting two sources in one call reports the "
                 "LOWEST bit as first_set_bit and counts BOTH rising edges");

    SafetyLinkClass link = make_link();
    link.initialized = true;

    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_PC_LINK | SAFETY_FAULT_SRC_APP, true) ==
                   ESP_OK,
               "asserting two sources in one call succeeds");

    safety_fault_edge_snapshot_t snap;
    TEST_CHECK(safety_link_get_fault_edges(&link, &snap) == ESP_OK, "get_fault_edges succeeds");
    TEST_CHECK(snap.count == 1, "one edge recorded for one call, even though two bits rose");
    TEST_CHECK(snap.entries[0].first_set_bit == 1u,
               "first_set_bit is PC_LINK's bit index (1), the lower of the two that rose (APP is bit 4)");
    TEST_CHECK(snap.counts.rising_count[1] == 1, "PC_LINK's own rising counter incremented");
    TEST_CHECK(snap.counts.rising_count[4] == 1, "APP's own rising counter ALSO incremented");
}

static void test_fault_edge_ring_wraps_and_keeps_oldest_to_newest_order(void)
{
    TEST_SECTION("safety_link_get_fault_edges -- wraparound: more than RING_LEN transitions keeps "
                 "only the most recent RING_LEN, in oldest-to-newest order, while total_recorded "
                 "keeps counting past the ring's capacity");

    fake_time_reset_all();
    SafetyLinkClass link = make_link();
    link.initialized = true;

    // Alternate MANUAL on/off. Each call is one transition (one edge), so
    // driving this SAFETY_LINK_FAULT_EDGE_RING_LEN + 5 times wraps the ring
    // by exactly 5 entries. 2026-09-27 (SAFETY_FAULT_MIN_HOLD_MS): each
    // deassert must be requested well past the hold time from its own
    // assert, or it would be deferred rather than recorded as an immediate
    // edge -- this test is exercising the ring/counters, not the hold-time
    // deferral (covered by its own tests above).
    uint32_t total_transitions = SAFETY_LINK_FAULT_EDGE_RING_LEN + 5u;
    for (uint32_t i = 0; i < total_transitions; i++) {
        bool assert_now = (i % 2u) == 0u;
        fake_time_advance_ms(301);
        TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_MANUAL, assert_now) == ESP_OK,
                   "each alternating transition succeeds");
    }

    safety_fault_edge_snapshot_t snap;
    TEST_CHECK(safety_link_get_fault_edges(&link, &snap) == ESP_OK, "get_fault_edges succeeds");
    TEST_CHECK(snap.count == SAFETY_LINK_FAULT_EDGE_RING_LEN,
               "count caps at the ring length once more transitions than that have occurred");
    TEST_CHECK(snap.total_recorded == total_transitions,
               "total_recorded keeps the true lifetime count, proving 5 older entries were "
               "overwritten rather than the ring silently growing");

    // The oldest kept entry is transition index 5 (0-indexed: transitions
    // 0..4 were overwritten). Transition i asserts iff i is even, so
    // transition 5 is a CLEAR (before=MANUAL, after=0).
    TEST_CHECK(snap.entries[0].source_mask_before == SAFETY_FAULT_SRC_MANUAL,
               "oldest surviving entry is transition #5, a clear (before == MANUAL)");
    TEST_CHECK(snap.entries[0].source_mask_after == 0u, "oldest surviving entry's after == 0");
    // The newest entry is the very last transition driven above (index
    // total_transitions-1 == 20, which is EVEN -- an assert, since even
    // indices assert).
    TEST_CHECK(snap.entries[snap.count - 1].source_mask_after == SAFETY_FAULT_SRC_MANUAL,
               "newest entry is the last transition driven (an assert, since index 20 is even)");
    TEST_CHECK(snap.counts.rising_count[0] == (total_transitions + 1u) / 2u,
               "MANUAL's rising-edge counter reflects every assert across the whole run, "
               "including the ones the ring itself no longer holds -- the counters never wrap "
               "along with the ring");
}

// ---------------------------------------------------------------------
// 2026-09-28 review: boot-clear bounded-retry tests. The old s_boot_clear_
// attempted one-shot latched permanently on the first ESP_OK send, so a
// Pico refusal (its own S6a release debounce not yet elapsed) burned the
// only attempt and left a genuinely-releasable stale S6a latched for the
// rest of the boot. These drive safety_apply_diag()/safety_link_service_
// boot_clear_if_pending() directly, with s_fake_tick_count standing in for
// xTaskGetTickCount() (see this file's own macro-shadow comment above the
// #include block).

// Common setup: a fresh link with a cached STATUS frame (so safety_link_
// send_clear_trip()'s diag-age staleness check, measured off cached_tick,
// never refuses locally) and boot-clean armed. Resets every one-shot/retry
// static this feature owns so tests don't see a previous test's state --
// same "explicit per-test reset" convention as s_stub_broadcast_* above.
static SafetyLinkClass boot_clear_test_setup(void)
{
    SafetyLinkClass link = make_link();
    link.initialized = true;
    s_fake_tick_count = 0;
    s_stub_broadcast_send_succeeds = true;
    s_stub_broadcast_reply_push = false;
    s_stub_broadcast_leading_push = false;

    uart_proto_message_t status;
    memset(&status, 0, sizeof(status));
    status.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    set_status_frame(status.payload, 0, 20.0f, 20.0f, 0, 0, 0, 0);
    status.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    TEST_CHECK(safety_apply_status(&link, &status) == true, "status frame primes cached_tick");

    safety_link_mark_boot_clean(); // resets s_boot_clear_attempts/last_attempt_tick too
    return link;
}

// Applies one TRIPPED/trip_reason DIAG frame and services whatever it
// queued. Returns the stub broadcast count immediately after. Refreshes the
// cached STATUS frame first (real STATUS traffic keeps arriving alongside
// DIAG on the real link) so safety_link_send_clear_trip()'s own diag-age
// staleness check (SAFETY_LINK_STALE_MS, 1500 ms) never refuses locally just
// because a test advanced s_fake_tick_count past it between attempts.
static unsigned drive_one_diag_and_service(SafetyLinkClass *link, uint8_t trip_reason)
{
    uart_proto_message_t status;
    memset(&status, 0, sizeof(status));
    status.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    set_status_frame(status.payload, 0, 20.0f, 20.0f, 0, 0, 0, 0);
    status.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    safety_apply_status(link, &status);

    uart_proto_message_t diag;
    memset(&diag, 0, sizeof(diag));
    diag.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    set_diag_frame(diag.payload, trip_reason, SAFETY_LINK_DIAG_STATE_TRIPPED);
    diag.length = SAFETY_LINK_DIAG_FRAME_LEN;
    TEST_CHECK(safety_apply_diag(link, &diag) == true, "DIAG frame decodes");
    safety_link_service_boot_clear_if_pending(link);
    return s_stub_broadcast_count;
}

// kilnlink audit 2026-10-09 M4: the 31-byte DIAG carries trip_seq and the
// ESP echoes it in a 4-byte CLEAR_TRIP; a 30-byte DIAG yields the legacy
// 3-byte clear; any other length is rejected.
static void m4_apply_diag(SafetyLinkClass *link, size_t len, uint8_t trip_seq, bool expect_ok)
{
    uart_proto_message_t diag;
    memset(&diag, 0, sizeof(diag));
    diag.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    set_diag_frame(diag.payload, SAFETY_LINK_TRIP_REASON_MAIN_FAULT, SAFETY_LINK_DIAG_STATE_TRIPPED);
    diag.payload[4] = (uint8_t)(1u << (SAFETY_LINK_TRIP_REASON_MAIN_FAULT - 1u)); /* trip_mask LE */
    diag.payload[5] = 0u;
    diag.payload[30] = trip_seq;
    /* A real Pico's uptime advances with wall time; the expected-uptime test compares against the ESP clock. */
    safety_put_u32_le(&diag.payload[6], 100000u + (uint32_t)s_fake_tick_count);
    diag.length = (uint16_t)len;
    TEST_CHECK(safety_apply_diag(link, &diag) == expect_ok,
               expect_ok ? "M4: DIAG frame of this length decodes"
                         : "M4: DIAG frame of this length is rejected");
}

static void test_m4_clear_trip_echoes_diag_trip_seq(void)
{
    TEST_SECTION("M4 -- safety_apply_diag accepts 30/31-byte DIAG; send_clear_trip echoes "
                 "trip_seq (4 bytes) only after a 31-byte DIAG");

    SafetyLinkClass link = boot_clear_test_setup();
    const uint16_t s6a_mask = (uint16_t)(1u << (SAFETY_LINK_TRIP_REASON_MAIN_FAULT - 1u));

    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN_V2, 0x2Bu, true);
    TEST_CHECK(link.cached.diag_trip_seq_known == true, "31-byte DIAG marks trip_seq known");
    TEST_CHECK(link.cached.diag_trip_seq == 0x2Bu, "31-byte DIAG caches byte30");

    unsigned base = s_stub_broadcast_count;
    TEST_CHECK(safety_link_send_clear_trip(&link) == ESP_OK, "bound clear sends");
    TEST_CHECK(s_stub_broadcast_count == base + 1u, "exactly one frame sent");
    TEST_CHECK(s_stub_broadcast_last_len == KILNLINK_CLEAR_TRIP_LEN_V2,
               "after a 31-byte DIAG the clear is the 4-byte bound form");
    TEST_CHECK(s_stub_broadcast_last_payload[0] == KILNLINK_CLEAR_TRIP_CMD, "cmd byte");
    TEST_CHECK((uint16_t)(s_stub_broadcast_last_payload[1] |
                          ((uint16_t)s_stub_broadcast_last_payload[2] << 8)) == s6a_mask,
               "mask bytes carry the S6a mask");
    TEST_CHECK(s_stub_broadcast_last_payload[3] == 0x2Bu, "byte3 echoes the DIAG trip_seq");

    // A later 30-byte DIAG (e.g. the Pico rebooted to an older image) must
    // forget the seq: the next clear is the legacy unbound 3-byte frame.
    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN, 0x77u, true);
    TEST_CHECK(link.cached.diag_trip_seq_known == false, "30-byte DIAG forgets trip_seq");
    base = s_stub_broadcast_count;
    TEST_CHECK(safety_link_send_clear_trip(&link) == ESP_OK, "legacy clear sends");
    TEST_CHECK(s_stub_broadcast_count == base + 1u, "exactly one frame sent");
    TEST_CHECK(s_stub_broadcast_last_len == KILNLINK_CLEAR_TRIP_LEN,
               "after a 30-byte DIAG the clear is the 3-byte legacy form");

    // Neither 29 nor 33 bytes is a DIAG; the cache keeps the last good one.
    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN_V3 + 1u, 0x11u, false);
    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN - 1u, 0x11u, false);
    TEST_CHECK(link.cached.diag_trip_seq_known == false,
               "rejected DIAG frames do not touch the cached trip_seq");
}

// kilnlink review LOW-1/2/4 (2026-10-09 v17 review).
static void low_fw_version(SafetyLinkClass *link, uint8_t boot_id, uint16_t proto)
{
    uart_proto_message_t fw_msg;
    memset(&fw_msg, 0, sizeof(fw_msg));
    fw_msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    fw_msg.length = set_fw_version_frame(fw_msg.payload, false, NULL, 0, NULL, 0, boot_id,
                                          /*config_version=*/0, /*config_crc=*/0);
    safety_apply_fw_version(link, &fw_msg);
    link->peer_version_known = true;
    link->peer_protocol_version = proto;
}

// REBOOTFX4 LOW-1: an inbox stall must not make one reboot count twice.
static void test_stalled_inbox_fw_version_does_not_double_count_reboot(void)
{
    TEST_SECTION("safety_apply_fw_version -- DIAG rx 20000 + FW_VERSION rx 20100 drained together at 23500 "
                 "is ONE reboot (REBOOTFX4 LOW-1)");
    SafetyLinkClass link = make_link();
    TickType_t saved_tick = s_fake_tick_count;
    low_fw_version(&link, 42u, 18u);
    link.diag_reannounce_count = SAFETY_DIAG_REANNOUNCE_MAX;
    s_fake_tick_count = 10000u;
    apply_diag_uptime_rx(&link, 600000u, 10000u);
    apply_diag_uptime_rx(&link, 601000u, 11000u);
    uint32_t seq0 = link.cached.pico_reboot_seq;
    s_fake_tick_count = 23500u; /* both frames drained after a 3.5 s inbox stall */
    apply_diag_uptime_rx(&link, 1500u, 20000u);
    uart_proto_message_t fw;
    memset(&fw, 0, sizeof(fw));
    fw.rx_ms = 20100u;
    fw.length = set_fw_version_frame(fw.payload, false, NULL, 0, NULL, 0, /*boot_id=*/43, 0, 0);
    safety_apply_fw_version(&link, &fw);
    TEST_CHECK(link.cached.pico_reboot_seq == seq0 + 1u, "FW_VERSION must not double count a stalled-inbox reboot");
    s_fake_tick_count = saved_tick;
}

// REBOOTFX4 LOW-2: a DIAG that sat in the inbox reads stale to the freshness gates.
static void test_diag_frame_age_uses_receive_time(void)
{
    TEST_SECTION("safety_link_get_status -- DIAG received 5000 ms before drain fails the 4500 ms freshness gate "
                 "(REBOOTFX4 LOW-2)");
    SafetyLinkClass link = make_link();
    TickType_t saved_tick = s_fake_tick_count;
    link.initialized = true;
    s_fake_tick_count = 6000u;
    apply_diag_uptime_rx(&link, 1000u, 1000u);
    TEST_CHECK(link.diag_tick == 1000u, "diag_tick is the receive stamp, not the drain time");
    safety_link_status_t st;
    memset(&st, 0, sizeof(st));
    TEST_CHECK(safety_link_get_status(&link, &st) == ESP_OK, "status read");
    TEST_CHECK(st.diag_frame_age_ms == 5000u, "age counts from receive");
    TEST_CHECK(st.diag_frame_age_ms > SAFETY_LINK_DIAG_FRESH_MS, "stalled-inbox DIAG is stale to the freshness gate");
    // Tick wrap: stamp near 2^32, now just past it.
    s_fake_tick_count = 100u;
    apply_diag_uptime_rx(&link, 1000u, UINT32_MAX - 99u);
    s_fake_tick_count = 300u;
    TEST_CHECK(safety_link_get_status(&link, &st) == ESP_OK && st.diag_frame_age_ms == 400u, "age is wrap-safe");
    s_fake_tick_count = saved_tick;
}

// REBOOTFX4 INFO-1: pin the ms units of rx_ms at the uptime consumer (a /1000 slip must go red).
static void test_rx_ms_units_pinned_at_uptime_consumer(void)
{
    TEST_SECTION("safety_apply_diag -- a Pico that rebooted during a 600 s receive gap is counted (ms units, "
                 "REBOOTFX4 INFO-1)");
    SafetyLinkClass link = make_link();
    TickType_t saved_tick = s_fake_tick_count;
    low_fw_version(&link, 42u, 18u);
    link.diag_reannounce_count = SAFETY_DIAG_REANNOUNCE_MAX;
    apply_diag_uptime_rx(&link, 5000u, 1000u);
    apply_diag_uptime_rx(&link, 5700u, 601000u); /* on-schedule would be ~605000; 5700 is a fresh boot */
    TEST_CHECK(link.pico_reboot_by_uptime_count == 1u, "reboot across a 600 s gap counted");
    s_fake_tick_count = saved_tick;
}

static void test_low1_pico_reboot_forgets_cached_diag_trip_seq(void)
{
    TEST_SECTION("LOW-1 -- a Pico reboot forgets the cached DIAG trip_seq, so a stale bound "
                 "clear cannot match the new boot's seq-1 trip");
    SafetyLinkClass link = boot_clear_test_setup();
    low_fw_version(&link, 42u, 17u);
    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN_V2, 1u, true);
    TEST_CHECK(link.cached.diag_trip_seq_known && link.cached.diag_trip_seq == 1u, "setup: seq 1 cached");
    low_fw_version(&link, 43u, 17u); // boot_id change = Pico reboot
    TEST_CHECK(link.cached.diag_trip_seq_known == false, "reboot clears diag_trip_seq_known");
    TEST_CHECK(link.cached.diag_trip_seq == 0u, "reboot clears the cached seq");
    unsigned base = s_stub_broadcast_count;
    TEST_CHECK(safety_link_send_clear_trip(&link) == ESP_OK, "clear still sends");
    TEST_CHECK(s_stub_broadcast_count == base + 1u && s_stub_broadcast_last_len == KILNLINK_CLEAR_TRIP_LEN,
               "the clear is the unbound form, never the stale seq-1 bound form");
}

// TEST_TRIP WP3 (docs/TEST_TRIP_PLAN.md sec 2.2): 32-byte DIAG, V3 CLEAR_TRIP, TEST_TRIP.
static void v3_apply_diag(SafetyLinkClass *link, uint8_t state, uint8_t trip_seq, uint8_t boot_id)
{
    uart_proto_message_t diag;
    memset(&diag, 0, sizeof(diag));
    diag.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    set_diag_frame(diag.payload, state == SAFETY_LINK_DIAG_STATE_TRIPPED ? 4u : 0u, state);
    diag.payload[4] = state == SAFETY_LINK_DIAG_STATE_TRIPPED ? 0x08u : 0u;
    diag.payload[30] = trip_seq;
    diag.payload[31] = boot_id;
    diag.length = SAFETY_LINK_DIAG_FRAME_LEN_V3;
    TEST_CHECK(safety_apply_diag(link, &diag) == true, "32-byte DIAG decodes");
}

static void test_v3_diag_caches_boot_id_and_clear_is_bound(void)
{
    TEST_SECTION("protocol 18 -- 32-byte DIAG caches pico_boot_id; CLEAR_TRIP is the 5-byte "
                 "bound form only then; 30/31-byte DIAG forgets it; Pico reboot forgets it");
    SafetyLinkClass link = boot_clear_test_setup();
    v3_apply_diag(&link, SAFETY_LINK_DIAG_STATE_TRIPPED, 0x2Bu, 0x5Au);
    TEST_CHECK(link.cached.diag_boot_id_known && link.cached.diag_boot_id == 0x5Au, "boot id cached");
    TEST_CHECK(link.cached.diag_trip_seq_known && link.cached.diag_trip_seq == 0x2Bu, "trip_seq cached");
    unsigned base = s_stub_broadcast_count;
    TEST_CHECK(safety_link_send_clear_trip(&link) == ESP_OK, "clear sends");
    TEST_CHECK(s_stub_broadcast_count == base + 1u && s_stub_broadcast_last_len == KILNLINK_CLEAR_TRIP_LEN_V3,
               "clear is the 5-byte V3 form");
    TEST_CHECK(s_stub_broadcast_last_payload[3] == 0x2Bu && s_stub_broadcast_last_payload[4] == 0x5Au,
               "V3 clear carries trip_seq then pico_boot_id");

    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN_V2, 0x2Bu, true);
    TEST_CHECK(link.cached.diag_boot_id_known == false, "31-byte DIAG forgets the boot id");
    TEST_CHECK(safety_link_send_clear_trip(&link) == ESP_OK, "clear sends");
    TEST_CHECK(s_stub_broadcast_last_len == KILNLINK_CLEAR_TRIP_LEN_V2, "31-byte DIAG gives the 4-byte clear");
    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN, 0x2Bu, true);
    TEST_CHECK(safety_link_send_clear_trip(&link) == ESP_OK, "clear sends");
    TEST_CHECK(s_stub_broadcast_last_len == KILNLINK_CLEAR_TRIP_LEN, "30-byte DIAG gives the 3-byte clear");

    low_fw_version(&link, 42u, 18u);
    v3_apply_diag(&link, SAFETY_LINK_DIAG_STATE_TRIPPED, 1u, 0x5Au);
    low_fw_version(&link, 43u, 18u); // boot_id change = Pico reboot
    TEST_CHECK(link.cached.diag_boot_id_known == false && link.cached.diag_boot_id == 0u,
               "Pico reboot clears the cached boot id");
}

static void v3_apply_diag_uptime(SafetyLinkClass *link, uint32_t uptime_ms, uint8_t boot_id)
{
    uart_proto_message_t diag;
    memset(&diag, 0, sizeof(diag));
    diag.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    set_diag_frame(diag.payload, 0u, 0u);
    safety_put_u32_le(&diag.payload[6], uptime_ms);
    diag.payload[31] = boot_id;
    diag.length = SAFETY_LINK_DIAG_FRAME_LEN_V3;
    TEST_CHECK(safety_apply_diag(link, &diag) == true, "32-byte DIAG applied");
}

static void test_wp3_low1_reboot_counted_once_across_30_then_32_byte_diag(void)
{
    TEST_SECTION("WP3 review LOW-1 -- a Pico reboot counted by a 30-byte DIAG's uptime regression is "
                 "not counted again by the first 32-byte DIAG's changed boot id; the cached id follows");
    s_fake_tick_count = 0;
    SafetyLinkClass link = make_link();
    low_fw_version(&link, 42u, 18u);
    link.diag_reannounce_count = SAFETY_DIAG_REANNOUNCE_MAX; // isolate from the bounded re-announce
    apply_diag_uptime(&link, 600000u);
    apply_diag_uptime(&link, 601000u);
    uint32_t seq0 = link.cached.pico_reboot_seq;
    apply_diag_uptime(&link, 1500u); // new boot: uptime regressed, 30-byte DIAG (peer version still unknown)
    TEST_CHECK(link.pico_reboot_by_uptime_count == 1u && link.cached.pico_reboot_seq == seq0 + 1u,
               "30-byte DIAG counts the reboot once, by uptime");
    TEST_CHECK(link.pico_boot_id == 42u, "30-byte DIAG leaves the cached boot id on the OLD value");
    v3_apply_diag_uptime(&link, 2500u, 43u); // first 32-byte DIAG of the same boot: new boot id
    TEST_CHECK(link.cached.pico_reboot_seq == seq0 + 1u, "32-byte DIAG does NOT count the same reboot again");
    TEST_CHECK(link.pico_boot_id == 43u && link.cached.diag_boot_id_known && link.cached.diag_boot_id == 43u,
               "the new boot id is adopted (cached ids consistent)");
    // A genuine later reboot (outside the 3 s note window) with another id still counts once.
    s_fake_tick_count += 10000u;
    v3_apply_diag_uptime(&link, 12500u, 44u);
    TEST_CHECK(link.cached.pico_reboot_seq == seq0 + 2u, "a later boot id change is still a reboot");
    s_fake_tick_count = 0;
}

static void test_tripfx3_lowa_second_quick_reboot_within_note_window_counted(void)
{
    TEST_SECTION("TRIPFX3 LOW-A -- a V3 boot-id adoption consumes the uptime note, so a second quick reboot "
                 "inside the 3 s note window (seen only by a new boot id) is counted");
    s_fake_tick_count = 0;
    SafetyLinkClass link = make_link();
    low_fw_version(&link, 42u, 18u);
    link.diag_reannounce_count = SAFETY_DIAG_REANNOUNCE_MAX;
    apply_diag_uptime(&link, 600000u);
    apply_diag_uptime(&link, 601000u);
    uint32_t seq0 = link.cached.pico_reboot_seq;
    apply_diag_uptime(&link, 1500u);              /* boot A: counted by uptime, note set */
    v3_apply_diag_uptime(&link, 1600u, 43u);      /* boot A's first V3 DIAG adopts id 43 */
    TEST_CHECK(link.cached.pico_reboot_seq == seq0 + 1u && !link.reboot_noted_by_uptime,
               "boot A counted once and the note is consumed by the id adoption");
    s_fake_tick_count += 2000u;
    v3_apply_diag_uptime(&link, 1800u, 44u);      /* boot B: young, inside tolerance, new id */
    TEST_CHECK(link.cached.pico_reboot_seq == seq0 + 2u, "boot B (new id 44) is counted");
    TEST_CHECK(link.diag_tick == 2000u, "LOW-B: the DIAG apply stamps diag_tick (age of the DIAG itself, not cached_tick)");
    s_fake_tick_count = 0;
}

static void test_tripfx4_low2_diag_age_through_get_status_and_reboot_clear(void)
{
    TEST_SECTION("TRIPFX4 LOW-2 -- safety_link_get_status() reports diag_frame_age_ms as ms since the DIAG "
                 "(1 tick = 1 ms, not /100, not 0), 0 before any DIAG, and a Pico reboot clears diag_since_reboot");
    s_fake_tick_count = 0;
    SafetyLinkClass link = make_link();
    low_fw_version(&link, 42u, 18u);
    link.diag_reannounce_count = SAFETY_DIAG_REANNOUNCE_MAX;
    link.initialized = true; // safety_link_get_status() refuses ESP_ERR_INVALID_STATE otherwise
    safety_link_status_t st;
    memset(&st, 0, sizeof(st));
    TEST_CHECK(safety_link_get_status(&link, &st) == ESP_OK, "get_status before any DIAG");
    TEST_CHECK(!st.diag_ever_received && st.diag_frame_age_ms == 0u, "no DIAG yet -> age 0");
    s_fake_tick_count = 5000u;
    v3_apply_diag_uptime(&link, 600000u, 42u);
    v3_apply_diag_uptime(&link, 601000u, 42u);
    TEST_CHECK(safety_link_get_status(&link, &st) == ESP_OK, "get_status right after DIAG");
    TEST_CHECK(st.diag_ever_received && st.diag_since_reboot, "DIAG latched, since_reboot true");
    TEST_CHECK(st.diag_frame_age_ms == 0u, "age 0 on the tick the DIAG arrived");
    s_fake_tick_count += 3700u;
    TEST_CHECK(safety_link_get_status(&link, &st) == ESP_OK, "get_status 3700 ticks later");
    TEST_CHECK(st.diag_frame_age_ms == 3700u, "age is exactly the elapsed ticks (3700 ms), not scaled, not 0");
    s_fake_tick_count += 1000u;
    TEST_CHECK(safety_link_get_status(&link, &st) == ESP_OK, "get_status 4700 ticks later");
    TEST_CHECK(st.diag_frame_age_ms == 4700u, "age keeps growing past SAFETY_LINK_DIAG_FRESH_MS");
    /* Pico reboot (new boot id): since_reboot must read false until the next DIAG. */
    v3_apply_diag_uptime(&link, 1500u, 43u);
    TEST_CHECK(link.cached.pico_reboot_seq > 0u, "setup: reboot counted");
    safety_link_status_t st2;
    memset(&st2, 0, sizeof(st2));
    /* The reboot DIAG itself re-latches since_reboot; check the note directly on a reboot with no DIAG after. */
    safety_note_pico_reboot_locked(&link);
    TEST_CHECK(safety_link_get_status(&link, &st2) == ESP_OK, "get_status after reboot note");
    TEST_CHECK(!st2.diag_since_reboot, "Pico reboot clears diag_since_reboot until the next DIAG");
    s_fake_tick_count = 0;
}

static void test_wp3_info5_test_trip_result_counted_in_stats(void)
{
    TEST_SECTION("WP3 review INFO-5 -- the stats switch counts TEST_TRIP_RESULT (0x2F) and records its length");
    SafetyLinkClass link = boot_clear_test_setup();
    uint32_t before = link.stats.cmd_test_trip_result_count;
    safety_count_cmd_byte(&link, KILNLINK_TEST_TRIP_RESULT_CMD, KILNLINK_TEST_TRIP_RESULT_LEN);
    TEST_CHECK(link.stats.cmd_test_trip_result_count == before + 1u, "0x2F counted");
    TEST_CHECK(link.stats.last_test_trip_result_len == KILNLINK_TEST_TRIP_RESULT_LEN, "0x2F length recorded");
}

static void tt_set_reply(uint8_t outcome, uint8_t trip_seq)
{
    memset(&s_stub_broadcast_reply_msg, 0, sizeof(s_stub_broadcast_reply_msg));
    s_stub_broadcast_reply_msg.payload[0] = KILNLINK_TEST_TRIP_RESULT_CMD;
    s_stub_broadcast_reply_msg.payload[2] = outcome;
    s_stub_broadcast_reply_msg.payload[3] = trip_seq;
    s_stub_broadcast_reply_msg.length = KILNLINK_TEST_TRIP_RESULT_LEN;
    s_stub_broadcast_reply_push = true;
    s_stub_broadcast_advance_us = 500;
    s_stub_patch_request_id = true;
    s_stub_request_id_delta = 0u;
}

static void el01_apply_fresh_status(SafetyLinkClass *link)
{
    uart_proto_message_t status;
    memset(&status, 0, sizeof(status));
    status.rx_ms = (uint32_t)s_fake_tick_count;
    set_status_frame(status.payload, 0, 20.0f, 20.0f, 0, 0, 0, 0);
    status.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    safety_apply_status(link, &status);
}

static void test_el01_local_freshness_uses_diag_age_not_status_age(void)
{
    TEST_SECTION("EL-01 -- clear_trip/test_trip judge the DIAG frame's own age (4500 ms), not the STATUS tick");
    safety_link_test_trip_outcome_t oc;
    uint8_t seq;
    SafetyLinkClass link = boot_clear_test_setup();
    fake_inbox_reset();
    fake_time_reset_all();
    s_fake_tick_count = 0;
    v3_apply_diag(&link, SAFETY_LINK_DIAG_STATE_TRIPPED, 1u, 0x5Au);
    /* STATUS keeps arriving, DIAG stops: 3000 ms old is still fresh (<= 4500), STATUS age is irrelevant. */
    s_fake_tick_count = 3000;
    el01_apply_fresh_status(&link);
    unsigned base = s_stub_broadcast_count;
    TEST_CHECK(safety_link_send_clear_trip(&link) == ESP_OK, "EL-01: DIAG 3000 ms old (STATUS fresh) still clears");
    TEST_CHECK(s_stub_broadcast_count == base + 1u, "EL-01: that clear was sent");
    /* DIAG now 6000 ms old with a fresh STATUS: refused, nothing sent. */
    s_fake_tick_count = 6000;
    el01_apply_fresh_status(&link);
    base = s_stub_broadcast_count;
    TEST_CHECK(safety_link_send_clear_trip(&link) == ESP_ERR_INVALID_STATE,
               "EL-01: clear refused when the DIAG is older than 4500 ms though STATUS is fresh");
    TEST_CHECK(s_stub_broadcast_count == base, "EL-01: stale-DIAG clear sends nothing");
    TEST_CHECK(safety_link_send_test_trip(&link, &oc, &seq) == ESP_ERR_INVALID_STATE &&
                   oc == SAFETY_LINK_TEST_TRIP_LOCAL_STALE,
               "EL-01: test trip refused LOCAL_STALE on an old DIAG with fresh STATUS");
    TEST_CHECK(s_stub_broadcast_count == base, "EL-01: stale-DIAG test trip sends nothing");
}

static void test_send_test_trip(void)
{
    TEST_SECTION("safety_link_send_test_trip -- local refusals send nothing; happy path maps "
                 "outcome+trip_seq; request_id mismatch and silence are timeouts");
    safety_link_test_trip_outcome_t oc;
    uint8_t seq;
    SafetyLinkClass link = boot_clear_test_setup();
    fake_inbox_reset();
    fake_time_reset_all();

    unsigned base = s_stub_broadcast_count;
    TEST_CHECK(safety_link_send_test_trip(&link, &oc, &seq) == ESP_ERR_INVALID_STATE &&
                   oc == SAFETY_LINK_TEST_TRIP_LOCAL_STALE, "no DIAG -> LOCAL_STALE");
    TEST_CHECK(s_stub_broadcast_count == base, "stale sends nothing");

    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN_V2, 1u, true);
    TEST_CHECK(safety_link_send_test_trip(&link, &oc, &seq) == ESP_ERR_NOT_SUPPORTED &&
                   oc == SAFETY_LINK_TEST_TRIP_LOCAL_PEER_TOO_OLD, "no boot id -> LOCAL_PEER_TOO_OLD");
    TEST_CHECK(s_stub_broadcast_count == base, "too-old sends nothing");

    v3_apply_diag(&link, SAFETY_LINK_DIAG_STATE_TRIPPED, 1u, 0x5Au);
    TEST_CHECK(safety_link_send_test_trip(&link, &oc, &seq) == ESP_ERR_INVALID_STATE &&
                   oc == SAFETY_LINK_TEST_TRIP_LOCAL_ALREADY_TRIPPED, "tripped -> LOCAL_ALREADY_TRIPPED");
    TEST_CHECK(s_stub_broadcast_count == base, "tripped sends nothing");

    v3_apply_diag(&link, SAFETY_LINK_DIAG_STATE_ARMED, 1u, 0x5Au);
    tt_set_reply(KILNLINK_TEST_TRIP_OUTCOME_ACCEPTED, 9u);
    {
        /* saftyfx3 LOW-3: first request id is seeded from the RNG (not 1 after a reboot). */
        static const uint32_t seed[1] = { 0x40u };
        fake_sysinfo_script_random_sequence(seed, 1u);
    }
    TEST_CHECK(safety_link_send_test_trip(&link, &oc, &seq) == ESP_OK, "accepted call returns ESP_OK");
    TEST_CHECK(s_stub_broadcast_last_payload[2] == 0x41u,
               "first request_id is the RNG seed + 1, not a counter restarting at 1");
    TEST_CHECK(oc == SAFETY_LINK_TEST_TRIP_ACCEPTED && seq == 9u, "outcome ACCEPTED, trip_seq 9");
    TEST_CHECK(s_stub_broadcast_count == base + 1u && s_stub_broadcast_last_len == KILNLINK_TEST_TRIP_LEN &&
                   s_stub_broadcast_last_payload[0] == KILNLINK_TEST_TRIP_CMD &&
                   s_stub_broadcast_last_payload[1] == 0x5Au &&
                   s_stub_broadcast_last_payload[3] == KILNLINK_TEST_TRIP_MAGIC,
               "request names the cached boot id and carries the magic");

    tt_set_reply(KILNLINK_TEST_TRIP_OUTCOME_REFUSED_RATE_LIMIT, 0u);
    TEST_CHECK(safety_link_send_test_trip(&link, &oc, &seq) == ESP_OK &&
                   oc == SAFETY_LINK_TEST_TRIP_REFUSED_RATE_LIMIT, "rate-limit outcome passed through");
    TEST_CHECK(s_stub_broadcast_last_payload[2] == 0x42u,
               "second request_id is 0x42: the seed is consumed once per boot, not re-rolled per call");

    fake_inbox_reset();
    fake_time_reset_all();
    s_fake_inbox_advance_time_on_empty = true;
    tt_set_reply(KILNLINK_TEST_TRIP_OUTCOME_ACCEPTED, 9u);
    s_stub_request_id_delta = 1u;
    TEST_CHECK(safety_link_send_test_trip(&link, &oc, &seq) == ESP_ERR_TIMEOUT &&
                   oc == SAFETY_LINK_TEST_TRIP_NO_REPLY, "request_id mismatch -> timeout, not ACCEPTED");

    fake_inbox_reset();
    fake_time_reset_all();
    s_stub_patch_request_id = false;
    s_stub_broadcast_reply_push = false;
    s_fake_inbox_advance_time_on_empty = true;
    TEST_CHECK(safety_link_send_test_trip(&link, &oc, &seq) == ESP_ERR_TIMEOUT, "no reply -> timeout");
    fake_inbox_reset();
}

static void test_diag_reannounce_is_bounded(void)
{
    TEST_SECTION("residual -- 30-byte DIAGs from a >= 17 Pico owe at most MAX re-announces, GAP apart");
    SafetyLinkClass link = boot_clear_test_setup();
    s_boot_clean = false; // isolate from the boot-clear branch's own (separate) re-announce request
    low_fw_version(&link, 42u, 17u);
    link.reannounce_pending = false;
    link.diag_reannounce_count = 0u;

    unsigned owed = 0;
    for (unsigned i = 0; i < 6u; i++) {
        s_fake_tick_count = 1000u + i * 2100u; // each DIAG a full gap after the last
        m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN, 0u, true);
        if (link.reannounce_pending) {
            owed++;
            link.reannounce_pending = false; // safety_poll_task consumed it
        }
    }
    TEST_CHECK(owed == SAFETY_DIAG_REANNOUNCE_MAX, "burst: re-announce owed exactly MAX times at the fast gap");

    // SAFTY-LOW-2: after the burst the re-announce continues, slowly and boundedly, while the Pico
    // still sends 30-byte DIAGs (one lost ANNOUNCE must not last until the next reboot).
    uint32_t slow_base = link.diag_reannounce_last_ms;
    if (slow_base < (uint32_t)s_fake_tick_count) {
        slow_base = (uint32_t)s_fake_tick_count; // the ESP clock never runs backwards (uptime baseline)
    }
    owed = 0;
    for (unsigned i = 1; i <= 40u; i++) {
        s_fake_tick_count = slow_base + i * 2100u; // 84 s of 30-byte DIAGs
        m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN, 0u, true);
        if (link.reannounce_pending) {
            owed++;
            link.reannounce_pending = false;
        }
    }
    TEST_CHECK(owed >= 6u && owed <= 8u, "after the burst, a slow re-announce (about one per 10 s) continues");
    // A 31-byte DIAG ends it.
    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN_V2, 1u, true);
    s_fake_tick_count += 20000u;
    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN_V2, 1u, true);
    TEST_CHECK(!link.reannounce_pending, "binding learned: slow re-announce stops");
    low_fw_version(&link, 42u, 17u);
    link.reannounce_pending = false;
    link.diag_reannounce_count = 0u;

    // Rate limit: a fresh budget, DIAGs 100 ms apart owe only the first.
    low_fw_version(&link, 43u, 17u); // Pico boot_id change resets the budget
    link.reannounce_pending = false;
    TEST_CHECK(link.diag_reannounce_count == 0u, "Pico boot_id change resets the counter");
    owed = 0;
    for (unsigned i = 0; i < 10u; i++) {
        s_fake_tick_count = 100000u + i * 100u;
        m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN, 0u, true);
        if (link.reannounce_pending) {
            owed++;
            link.reannounce_pending = false;
        }
    }
    TEST_CHECK(owed == 1u, "DIAGs inside the gap owe a single re-announce");

    // A 31-byte DIAG proves the Pico learned our version: budget returns, nothing owed.
    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN_V2, 1u, true);
    TEST_CHECK(link.diag_reannounce_count == 0u && !link.reannounce_pending,
               "31-byte DIAG resets the budget and owes nothing");

    // A pre-17 Pico never sends byte 30: nothing owed.
    low_fw_version(&link, 44u, 16u);
    link.reannounce_pending = false;
    s_fake_tick_count = 900000u;
    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN, 0u, true);
    TEST_CHECK(!link.reannounce_pending, "protocol 16 peer: no re-announce");

    // Link-down reset.
    link.diag_reannounce_count = 2u;
    safety_reset_stale_peer_info_if_link_down(&link);
    TEST_CHECK(link.diag_reannounce_count == 0u,
               "link-down clears the counter");
    s_fake_tick_count = 0;
}

static void test_low2_boot_clear_waits_for_trip_seq_diag_on_v17_peer(void)
{
    TEST_SECTION("LOW-2 -- boot clear on a >= 17 peer does not spend an attempt on a 30-byte DIAG");
    SafetyLinkClass link = boot_clear_test_setup();
    low_fw_version(&link, 42u, 17u);
    link.reannounce_pending = false; // low_fw_version's boot_id change sets it; isolate the gate's own request
    unsigned base = s_stub_broadcast_count;
    TEST_CHECK(drive_one_diag_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT) == base,
               "30-byte DIAG from a v17 peer: no clear sent");
    TEST_CHECK(s_boot_clear_attempts == 0, "no attempt consumed");
    TEST_CHECK(link.reannounce_pending == true,
               "blocked gate re-announces so the Pico learns our version and sends the 31-byte DIAG");
    link.reannounce_pending = false;
    // Review LOW-1: inside the boot-clear window the re-announce is bounded too. With the budget spent,
    // a blocked-gate 30-byte DIAG owes nothing (the old unbounded branch would set it every DIAG).
    link.diag_reannounce_count = SAFETY_DIAG_REANNOUNCE_MAX;
    TEST_CHECK(drive_one_diag_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT) == base,
               "spent budget: still no clear sent");
    TEST_CHECK(link.reannounce_pending == false, "spent budget: boot-clear window owes no unbounded re-announce");
    TEST_CHECK(link.diag_reannounce_count > SAFETY_DIAG_REANNOUNCE_MAX, "exhaustion saturates (logged once)");
    link.diag_reannounce_count = 0u;
    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN_V2, 5u, true);
    safety_link_service_boot_clear_if_pending(&link);
    TEST_CHECK(s_stub_broadcast_count == base + 1u && s_stub_broadcast_last_len == KILNLINK_CLEAR_TRIP_LEN_V2,
               "31-byte DIAG: bound clear sent");
    TEST_CHECK(s_boot_clear_attempts == 1, "exactly one attempt consumed");

    // A peer older than 17 never sends byte 30: the unbound clear still goes.
    SafetyLinkClass old = boot_clear_test_setup();
    low_fw_version(&old, 42u, 16u);
    base = s_stub_broadcast_count;
    TEST_CHECK(drive_one_diag_and_service(&old, SAFETY_LINK_TRIP_REASON_MAIN_FAULT) == base + 1u,
               "peer < 17: 30-byte DIAG still gets the legacy clear");
}

static void diag_with_reason(SafetyLinkClass *link, uint32_t uptime_ms, uint8_t reason)
{
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    set_diag_frame(msg.payload, 0u, 0u);
    safety_put_u32_le(&msg.payload[6], uptime_ms);
    msg.payload[10] = reason;
    msg.length = SAFETY_LINK_DIAG_FRAME_LEN;
    TEST_CHECK(safety_apply_diag(link, &msg) == true, "DIAG frame applied");
}

static void fw_version_with_boot_id(SafetyLinkClass *link, uint8_t boot_id)
{
    uart_proto_message_t fw;
    memset(&fw, 0, sizeof(fw));
    fw.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    fw.length = set_fw_version_frame(fw.payload, false, NULL, 0, NULL, 0, boot_id, 0, 0);
    safety_apply_fw_version(link, &fw);
}

static void apply_diag_v3(SafetyLinkClass *link, uint32_t uptime_ms, uint8_t boot_id)
{
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    set_diag_frame(msg.payload, 0u, 0u);
    safety_put_u32_le(&msg.payload[6], uptime_ms);
    msg.payload[31] = boot_id;
    msg.length = SAFETY_LINK_DIAG_FRAME_LEN_V3;
    TEST_CHECK(safety_apply_diag(link, &msg) == true, "V3 DIAG applied");
}

static void test_reboot_counted_once_per_diag_all_signals(void)
{
    TEST_SECTION("rebootfx2 review items 1+2 -- at most ONE reboot count per DIAG across uptime regression "
                 "and DIAG boot_id change; the cached id follows every V3 DIAG");
    s_fake_tick_count = 0;
    SafetyLinkClass link = make_link();
    fw_version_with_boot_id(&link, 42u);
    apply_diag_v3(&link, 600000u, 42u);
    uint32_t s0 = link.cached.pico_reboot_seq;
    /* both signals fire on the same DIAG: uptime regressed AND boot id changed */
    apply_diag_v3(&link, 1500u, 77u);
    TEST_CHECK(link.cached.pico_reboot_seq == s0 + 1u, "MUST GO RED if uptime+boot_id count twice");
    TEST_CHECK(link.pico_boot_id == 77u, "cached boot id follows the DIAG");
    fw_version_with_boot_id(&link, 77u);
    TEST_CHECK(link.cached.pico_reboot_seq == s0 + 1u, "FW_VERSION with the already-cached id does not recount");

    /* boot_id change alone (uptime did not regress) counts once, and the DIAG cache is rebuilt after */
    apply_diag_v3(&link, 3500u, 77u);
    apply_diag_v3(&link, 5500u, 78u);
    TEST_CHECK(link.cached.pico_reboot_seq == s0 + 2u, "boot_id change alone counts once");
    TEST_CHECK(link.cached.diag_boot_id_known && link.cached.diag_boot_id == 78u, "diag cache re-established");
    fw_version_with_boot_id(&link, 78u);
    TEST_CHECK(link.cached.pico_reboot_seq == s0 + 2u, "following FW_VERSION: no second count");

    /* time bound: a stale uptime note does not suppress a later, independent boot_id change */
    SafetyLinkClass t = make_link();
    fw_version_with_boot_id(&t, 42u);
    apply_diag_uptime(&t, 600000u);
    apply_diag_uptime(&t, 1500u); /* counted by uptime, flag set */
    uint32_t t0 = t.cached.pico_reboot_seq;
    s_fake_tick_count = 60000u; /* well past SAFETY_REBOOT_NOTE_WINDOW_MS */
    fw_version_with_boot_id(&t, 43u);
    TEST_CHECK(t.cached.pico_reboot_seq == t0 + 1u, "MUST GO RED if a stale flag still suppresses the count");
    s_fake_tick_count = 0;
}

static void test_reboot_counted_once_diag_before_fw_version(void)
{
    TEST_SECTION("firing audit 2 MED-1 (P1) -- a reboot across a link-down whose FW_VERSION burst was "
                 "lost: the new boot's DIAG lands first, the FW_VERSION second; ONE reboot, ONE seq bump");
    SafetyLinkClass link = make_link();
    link.ever_received = true;
    link.cached_tick = 0;
    fw_version_with_boot_id(&link, 42u);
    apply_diag_uptime(&link, 600000u);
    uint32_t s0 = link.cached.pico_reboot_seq;
    link.cached_tick = 1; /* link down */
    safety_reset_stale_peer_info_if_link_down(&link);
    apply_diag_uptime(&link, 1500u); /* new boot, DIAG first */
    TEST_CHECK(link.cached.pico_reboot_seq == s0 + 1u && link.reboot_noted_by_uptime, "DIAG path counted the reboot");
    fw_version_with_boot_id(&link, 43u); /* its FW_VERSION, new boot_id */
    TEST_CHECK(link.cached.pico_reboot_seq == s0 + 1u, "MUST GO RED if the FW_VERSION counts the same reboot again");
    TEST_CHECK(link.cached.diag_since_reboot == true, "new boot's DIAG stays valid (not re-marked old-boot)");
    TEST_CHECK(link.pico_uptime_baseline_known == true, "baseline kept");
    TEST_CHECK(link.pico_boot_id == 43u && !link.reboot_noted_by_uptime, "new id recorded, flag consumed");
    apply_diag_uptime(&link, 3500u);
    TEST_CHECK(link.cached.pico_reboot_seq == s0 + 1u, "no further count");
    // A later, genuine boot_id change (flag clear) counts normally.
    fw_version_with_boot_id(&link, 44u);
    TEST_CHECK(link.cached.pico_reboot_seq == s0 + 2u, "an independent boot_id change still counts");

    // Normal order (FW_VERSION first, then DIAG) counts once too.
    SafetyLinkClass n = make_link();
    fw_version_with_boot_id(&n, 42u);
    apply_diag_uptime(&n, 600000u);
    uint32_t n0 = n.cached.pico_reboot_seq;
    fw_version_with_boot_id(&n, 43u);
    apply_diag_uptime(&n, 900u);
    TEST_CHECK(n.cached.pico_reboot_seq == n0 + 1u, "FW_VERSION-first order counts the reboot once");

    // The flag does not survive a link-down: in doubt, count.
    SafetyLinkClass d = make_link();
    d.ever_received = true;
    d.cached_tick = 0;
    fw_version_with_boot_id(&d, 42u);
    apply_diag_uptime(&d, 600000u);
    apply_diag_uptime(&d, 1500u);
    TEST_CHECK(d.reboot_noted_by_uptime, "setup: flag set");
    d.cached_tick = 1;
    safety_reset_stale_peer_info_if_link_down(&d);
    TEST_CHECK(!d.reboot_noted_by_uptime, "link-down clears the flag");
}

static void test_long_outage_repeat_boot_id_reboot_detected(void)
{
    TEST_SECTION("firing audit 2 LOW-1/LOW-2 -- DIAG uptime is compared with baseline + ESP elapsed time");
    TickType_t saved = s_fake_tick_count;
    // Kept running over a 300 s outage: no reboot.
    SafetyLinkClass a = make_link();
    s_fake_tick_count = 1000;
    apply_diag_uptime(&a, 20000u);
    s_fake_tick_count = 301000;
    apply_diag_uptime(&a, 320000u);
    TEST_CHECK(a.pico_reboot_by_uptime_count == 0u, "kept running across a long outage is not a reboot");
    // Rebooted during the outage, new uptime already past the old baseline.
    SafetyLinkClass b = make_link();
    s_fake_tick_count = 1000;
    apply_diag_uptime(&b, 20000u);
    s_fake_tick_count = 301000;
    apply_diag_uptime(&b, 100000u);
    TEST_CHECK(b.pico_reboot_by_uptime_count == 1u, "MUST GO RED if uptime >= old baseline hides the reboot (LOW-1)");
    // Outage spanning the 32-bit wrap by more than the old 120 s band.
    SafetyLinkClass w = make_link();
    s_fake_tick_count = 1000;
    apply_diag_uptime(&w, UINT32_MAX - 600000u);
    s_fake_tick_count = 901000;
    apply_diag_uptime(&w, 300000u - 1u);
    TEST_CHECK(w.pico_reboot_by_uptime_count == 0u, "wrap-spanning outage is not a reboot (LOW-2)");
    s_fake_tick_count = saved;
}

static void test_low4_link_down_invalidates_uptime_baseline(void)
{
    TEST_SECTION("firing audit 2 MED-1 -- link-down KEEPS the DIAG uptime baseline; a same-boot_id "
                 "reboot across the outage is detected, a plain blip/long outage is not");
    /* genuine blip / long outage, same id, uptime advanced: not a reboot */
    SafetyLinkClass link = make_link();
    link.ever_received = true;
    link.cached_tick = 0;
    apply_diag_uptime(&link, 600000u);
    link.cached_tick = 1; /* link down */
    safety_reset_stale_peer_info_if_link_down(&link);
    TEST_CHECK(link.pico_uptime_baseline_known == true, "MUST GO RED if link-down clears the baseline");
    uint32_t seq0 = link.cached.pico_reboot_seq;
    apply_diag_uptime(&link, 900000u);
    TEST_CHECK(link.pico_reboot_by_uptime_count == 0u && link.cached.pico_reboot_seq == seq0,
               "uptime advanced across the outage is not a reboot");
    /* wrap across the outage is still not a reboot */
    SafetyLinkClass w = make_link();
    w.ever_received = true;
    w.cached_tick = 0;
    apply_diag_uptime(&w, UINT32_MAX - 1000u);
    w.cached_tick = 1;
    safety_reset_stale_peer_info_if_link_down(&w);
    apply_diag_uptime(&w, 500u);
    TEST_CHECK(w.pico_reboot_by_uptime_count == 0u, "32-bit wrap across an outage is not a reboot");
    /* same-id reboot across link-down, benign (reason 1) and fatal (reason 2) causes */
    for (uint8_t reason = 1u; reason <= 2u; reason++) {
        SafetyLinkClass r = make_link();
        r.ever_received = true;
        r.cached_tick = 0;
        apply_diag_uptime(&r, 600000u);
        uint32_t s0 = r.cached.pico_reboot_seq;
        r.cached_tick = 1;
        safety_reset_stale_peer_info_if_link_down(&r);
        diag_with_reason(&r, 1500u, reason);
        TEST_CHECK(r.pico_reboot_by_uptime_count == 1u && r.cached.pico_reboot_seq == s0 + 1u,
                   "same-id reboot after link-down detected on the first DIAG");
        TEST_CHECK(r.cached.diag_boot_reason == reason, "boot cause of the new boot is cached for classification");
    }
}

static void test_boot_clear_refused_then_retried_succeeds(void)
{
    TEST_SECTION("safety_link_service_boot_clear_if_pending -- a Pico-refused clear "
                 "(DIAG still TRIPPED/MAIN_FAULT afterward) is retried after the spacing "
                 "gap rather than burned as a one-shot, and a later DIAG showing the trip "
                 "gone (Pico accepted it) needs no further send");

    SafetyLinkClass link = boot_clear_test_setup();
    unsigned base = s_stub_broadcast_count;

    // First DIAG: still tripped -- this is the boot-clear's very first
    // attempt, so it always sends regardless of spacing.
    TEST_CHECK(drive_one_diag_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT) == base + 1,
               "first attempt sends CLEAR_TRIP");
    TEST_CHECK(s_boot_clear_attempts == 1, "one attempt is now counted");

    // "Refused": the Pico's DIAG still reports TRIPPED/MAIN_FAULT right
    // away, before the retry-spacing gap has elapsed. Must NOT resend.
    TEST_CHECK(drive_one_diag_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT) == base + 1,
               "an immediate re-refusal within the spacing gap is not retried yet");
    TEST_CHECK(s_boot_clear_attempts == 1, "attempt count unchanged while inside the gap");

    // Advance past the spacing gap; still tripped -- now eligible to retry.
    s_fake_tick_count += SAFETY_LINK_BOOT_CLEAR_RETRY_GAP_MS;
    TEST_CHECK(drive_one_diag_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT) == base + 2,
               "once the spacing gap has elapsed, a still-refused clear is retried");
    TEST_CHECK(s_boot_clear_attempts == 2, "second attempt now counted");

    // The Pico accepted this retry: the next DIAG no longer shows TRIPPED.
    // No further send should happen -- "confirmed acceptance" is exactly
    // this condition, not a separate flag.
    s_fake_tick_count += SAFETY_LINK_BOOT_CLEAR_RETRY_GAP_MS;
    uart_proto_message_t cleared;
    memset(&cleared, 0, sizeof(cleared));
    cleared.rx_ms = (uint32_t)s_fake_tick_count; /* REBOOTFX4 LOW-3: real receive stamps the frame */
    set_diag_frame(cleared.payload, 0, SAFETY_LINK_DIAG_STATE_ARMED);
    cleared.length = SAFETY_LINK_DIAG_FRAME_LEN;
    TEST_CHECK(safety_apply_diag(&link, &cleared) == true, "cleared DIAG frame decodes");
    safety_link_service_boot_clear_if_pending(&link);
    TEST_CHECK(s_stub_broadcast_count == base + 2, "no further send once the Pico's own DIAG shows "
                                                     "the trip is gone");
    TEST_CHECK(s_boot_clear_attempts == 2, "attempt count stays at 2 -- success needed no 3rd attempt");

    // Review fix: a NEW S6a arriving after the Pico accepted the clear, still
    // inside the 30 s window with a spare retry slot, must NOT be auto-cleared.
    s_fake_tick_count += SAFETY_LINK_BOOT_CLEAR_RETRY_GAP_MS;
    TEST_CHECK(drive_one_diag_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT) == base + 2,
               "an S6a re-latched after an accepted clear is never auto-cleared by a leftover slot");
    TEST_CHECK(s_boot_clean == false, "accepted clear closes the boot-clean window for good");
}

static void test_boot_clear_stops_after_own_fault_source_rises(void)
{
    TEST_SECTION("safety_link_service_boot_clear_if_pending -- once a clear has gone out, "
                 "a rising edge on any of this board's own fault sources closes the retry "
                 "window, even after that source is released again (fault_sources back to 0)");

    fake_time_reset_all();
    SafetyLinkClass link = boot_clear_test_setup();
    unsigned base = s_stub_broadcast_count;

    TEST_CHECK(drive_one_diag_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT) == base + 1,
               "first attempt sends CLEAR_TRIP");

    // This board genuinely asserts its fault line (e.g. a link blip or a PC
    // SET_FAULT), holds it past SAFETY_FAULT_MIN_HOLD_MS, then releases it.
    s_fake_tick_count += 500u;
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_MANUAL, true) == ESP_OK, "assert");
    fake_time_advance_us((uint64_t)(SAFETY_FAULT_MIN_HOLD_MS + 1u) * 1000u);
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_MANUAL, false) == ESP_OK, "release");
    TEST_CHECK(link.fault_sources == 0u, "fault_sources back to 0 -- the old gate alone would pass");

    s_fake_tick_count += SAFETY_LINK_BOOT_CLEAR_RETRY_GAP_MS;
    TEST_CHECK(drive_one_diag_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT) == base + 1,
               "no retry once this board has raised a fault since the last attempt");
    TEST_CHECK(s_boot_clean == false, "window closed");
}

static void test_boot_clear_persistent_refusal_gives_up_after_bound(void)
{
    TEST_SECTION("safety_link_service_boot_clear_if_pending -- a persistently refused clear "
                 "(DIAG never stops showing TRIPPED/MAIN_FAULT) gives up after "
                 "SAFETY_LINK_BOOT_CLEAR_MAX_ATTEMPTS attempts and never floods the link");

    SafetyLinkClass link = boot_clear_test_setup();
    unsigned base = s_stub_broadcast_count;

    for (unsigned i = 0; i < SAFETY_LINK_BOOT_CLEAR_MAX_ATTEMPTS; i++) {
        unsigned expect = base + i + 1;
        TEST_CHECK(drive_one_diag_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT) == expect,
                   "attempt N sends while under the bound");
        s_fake_tick_count += SAFETY_LINK_BOOT_CLEAR_RETRY_GAP_MS;
    }
    TEST_CHECK(s_boot_clear_attempts == SAFETY_LINK_BOOT_CLEAR_MAX_ATTEMPTS,
               "attempt count reaches exactly the bound");

    unsigned after_bound = s_stub_broadcast_count;
    // Keep offering a still-tripped DIAG, well past the spacing gap each
    // time -- a genuinely persistent trip must not be retried forever.
    for (unsigned i = 0; i < 5; i++) {
        s_fake_tick_count += SAFETY_LINK_BOOT_CLEAR_RETRY_GAP_MS;
        drive_one_diag_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT);
    }
    TEST_CHECK(s_stub_broadcast_count == after_bound,
               "no further sends past the bound, no matter how long the trip persists");
    TEST_CHECK(s_boot_clear_attempts == SAFETY_LINK_BOOT_CLEAR_MAX_ATTEMPTS,
               "attempt count never exceeds the bound");
}

/* M-b: an i_present_a above the Pico ceiling is clamped before every push. */
static void test_set_param_clamps_i_present_a(void)
{
    TEST_SECTION("M-b -- ESP clamps i_present_a (0x0301) to 20 A before pushing to the Pico");
    kilnlink_set_param_t m = { .param_id = 0x0301u, .type = KILNLINK_PARAM_TYPE_F32 };
    m.value.f32_val = 35.0f;
    TEST_CHECK(kilnlink_set_param_clamp_i_present(&m) && m.value.f32_val == 20.0f, "35 A clamps to 20 A");
    m.value.f32_val = 5.0f;
    TEST_CHECK(!kilnlink_set_param_clamp_i_present(&m) && m.value.f32_val == 5.0f, "5 A untouched");
    m.value.f32_val = 35.0f;
    m.param_id = 0x0302u;
    TEST_CHECK(!kilnlink_set_param_clamp_i_present(&m) && m.value.f32_val == 35.0f, "other ids untouched");
}

static void test_boot_clear_never_fires_for_a_non_s6a_trip(void)
{
    TEST_SECTION("safety_link_service_boot_clear_if_pending -- a trip reason other than "
                 "SAFETY_LINK_TRIP_REASON_MAIN_FAULT (S6a) is never cleared by the boot-clean "
                 "one-shot/retry mechanism, no matter how the DIAG otherwise looks");

    SafetyLinkClass link = boot_clear_test_setup();
    unsigned base = s_stub_broadcast_count;

    uint8_t non_s6a_reason = SAFETY_LINK_TRIP_REASON_MAIN_FAULT + 1u; // any other reason code
    for (unsigned i = 0; i < 3; i++) {
        drive_one_diag_and_service(&link, non_s6a_reason);
        s_fake_tick_count += SAFETY_LINK_BOOT_CLEAR_RETRY_GAP_MS;
    }
    TEST_CHECK(s_stub_broadcast_count == base, "no CLEAR_TRIP is ever sent for a non-S6a trip reason");
    TEST_CHECK(s_boot_clear_attempts == 0, "attempt count stays at 0 -- this trip is simply not "
                                            "this mechanism's to clear");
}


// Owner 2026-11-29 (update leaves the kiln ready): the update-reboot window reuses the boot-clean machinery,
// strictly S6a with trip_mask exactly 0x0020, and only while armed.
static unsigned drive_one_diag_mask_and_service(SafetyLinkClass *link, uint8_t trip_reason, uint16_t mask)
{
    uart_proto_message_t status;
    memset(&status, 0, sizeof(status));
    status.rx_ms = (uint32_t)s_fake_tick_count;
    set_status_frame(status.payload, 0, 20.0f, 20.0f, 0, 0, 0, 0);
    status.length = SAFETY_LINK_STATUS_FRAME_LEN_V1;
    safety_apply_status(link, &status);
    uart_proto_message_t diag;
    memset(&diag, 0, sizeof(diag));
    diag.rx_ms = (uint32_t)s_fake_tick_count;
    set_diag_frame(diag.payload, trip_reason, SAFETY_LINK_DIAG_STATE_TRIPPED);
    diag.payload[4] = (uint8_t)(mask & 0xFFu);
    diag.payload[5] = (uint8_t)(mask >> 8);
    diag.length = SAFETY_LINK_DIAG_FRAME_LEN;
    TEST_CHECK(safety_apply_diag(link, &diag) == true, "DIAG frame decodes");
    safety_link_service_boot_clear_if_pending(link);
    return s_stub_broadcast_count;
}

static void test_update_clear_arms_and_clears_only_exact_s6a(void)
{
    TEST_SECTION("update-reboot trip clear -- armed window clears S6a with mask exactly 0x0020, is closed by "
                 "disarm, and never clears S6a combined with another guard or any other reason");

    /* disarmed: nothing is sent */
    SafetyLinkClass link = boot_clear_test_setup();
    safety_link_disarm_update_trip_clear();
    unsigned base = s_stub_broadcast_count;
    TEST_CHECK(!safety_link_update_trip_clear_armed(), "disarmed");
    TEST_CHECK(drive_one_diag_mask_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT, 0x0020u) == base,
               "disarmed: an S6a is not cleared");

    /* armed + exact S6a: one CLEAR_TRIP */
    link = boot_clear_test_setup();
    safety_link_arm_update_trip_clear(&link);
    TEST_CHECK(safety_link_update_trip_clear_armed(), "armed");
    base = s_stub_broadcast_count;
    TEST_CHECK(drive_one_diag_mask_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT, 0x0020u) == base,
               "armed but the Pico reboot not yet seen: an S6a is not attributable, not cleared");
    safety_note_pico_reboot_locked(&link);
    TEST_CHECK(drive_one_diag_mask_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT, 0x0020u) == base + 1u,
               "armed: exact S6a mask 0x0020 is cleared");

    /* armed + S6a plus another latched guard (S1 = bit 0): never */
    link = boot_clear_test_setup();
    safety_link_arm_update_trip_clear(&link);
    base = s_stub_broadcast_count;
    TEST_CHECK(drive_one_diag_mask_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT, 0x0021u) == base,
               "armed: S6a|S1 (mask 0x0021) is NOT cleared");
    TEST_CHECK(drive_one_diag_mask_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT, 0x0060u) == base,
               "armed: S6a|S6b (mask 0x0060) is NOT cleared");

    /* armed + S1 alone / S12-ish other reasons: never */
    link = boot_clear_test_setup();
    safety_link_arm_update_trip_clear(&link);
    base = s_stub_broadcast_count;
    TEST_CHECK(drive_one_diag_mask_and_service(&link, 1u, 0x0001u) == base, "armed: S1 is NOT cleared");
    TEST_CHECK(drive_one_diag_mask_and_service(&link, 12u, 0x0800u) == base, "armed: reason 12 is NOT cleared");

    /* disarm closes an open window */
    link = boot_clear_test_setup();
    safety_link_arm_update_trip_clear(&link);
    safety_link_disarm_update_trip_clear();
    base = s_stub_broadcast_count;
    TEST_CHECK(drive_one_diag_mask_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT, 0x0020u) == base,
               "disarm closes the window");

    /* window expiry */
    link = boot_clear_test_setup();
    safety_link_arm_update_trip_clear(&link);
    safety_note_pico_reboot_locked(&link);
    s_fake_tick_count += SAFETY_LINK_BOOT_CLEAN_WINDOW_MS + 1u;
    base = s_stub_broadcast_count;
    TEST_CHECK(drive_one_diag_mask_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT, 0x0020u) == base,
               "an expired window clears nothing");
}

static void test_update_clear_attribution_and_slow_return(void)
{
    TEST_SECTION("update-reboot trip clear -- an own fault source that rose and fell since arm keeps the S6a "
                 "latched; a slow Pico return still gets its full window; reboot note forgets the cached slot");

    /* unrelated own fault rose and fell after arm, before the reboot: never cleared */
    fake_time_reset_all();
    SafetyLinkClass link = boot_clear_test_setup();
    safety_link_arm_update_trip_clear(&link);
    s_fake_tick_count += 100u;
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_MANUAL, true) == ESP_OK, "assert");
    fake_time_advance_us((uint64_t)(SAFETY_FAULT_MIN_HOLD_MS + 1u) * 1000u);
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_MANUAL, false) == ESP_OK, "release");
    TEST_CHECK(link.fault_sources == 0u, "fault_sources back to 0");
    s_fake_tick_count += 500u;
    safety_note_pico_reboot_locked(&link);
    unsigned base = s_stub_broadcast_count;
    TEST_CHECK(drive_one_diag_mask_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT, 0x0020u) == base,
               "unrelated S6a (own fault rose and fell in the window) stays latched");
    TEST_CHECK(!safety_link_update_trip_clear_armed(), "window closed for good");

    /* slow return: reboot seen 80 s after arm, DIAG at 100 s still clears */
    fake_time_reset_all();
    link = boot_clear_test_setup();
    safety_link_arm_update_trip_clear(&link);
    s_fake_tick_count += 80u * 1000u;
    safety_note_pico_reboot_locked(&link);
    s_fake_tick_count += 20u * 1000u; /* past the 90 s arm window, inside 30 s of the Pico being seen back */
    base = s_stub_broadcast_count;
    TEST_CHECK(drive_one_diag_mask_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT, 0x0020u) == base + 1u,
               "slow return: S6a still clears, the window started when the Pico was seen back");

    /* stale slot: the reboot note forgets the cached slot until the new boot's Frame A */
    link = boot_clear_test_setup();
    link.cached.pico_active_slot_known = true;
    link.cached.pico_active_slot_is_b = true;
    safety_note_pico_reboot_locked(&link);
    TEST_CHECK(!link.cached.pico_active_slot_known, "reboot note clears pico_active_slot_known");
}

static void test_update_clear_safety_link_rise_before_return_tolerated(void)
{
    TEST_SECTION("update-reboot trip clear -- the update's own SAFETY_LINK source rise between arm and the Pico "
                 "return does not close the window; the same source rising AFTER the Pico is back, or any "
                 "other source, still does");

    /* SAFETY_LINK rises (link drops during the reboot) before the Pico is back: still cleared */
    fake_time_reset_all();
    SafetyLinkClass link = boot_clear_test_setup();
    safety_link_arm_update_trip_clear(&link);
    s_fake_tick_count += 100u;
    link.peer_version_known = false;
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_SAFETY_LINK, true) == ESP_OK, "assert link");
    fake_time_advance_us((uint64_t)(SAFETY_FAULT_MIN_HOLD_MS + 1u) * 1000u);
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_SAFETY_LINK, false) == ESP_OK, "release link");
    s_fake_tick_count += 500u;
    safety_note_pico_reboot_locked(&link);
    link.peer_version_known = true;
    TEST_CHECK(link.fault_sources == 0u, "fault sources clear before the Pico returns");
    TEST_CHECK(safety_link_update_trip_clear_armed(), "update window still armed before the Pico returns");
    unsigned base = s_stub_broadcast_count;
    TEST_CHECK(drive_one_diag_mask_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT, 0x0020u) == base + 1u,
               "SAFETY_LINK rise before the Pico returned does not close the update window");

    /* SAFETY_LINK rises again after the Pico is back: closed for good */
    fake_time_reset_all();
    link = boot_clear_test_setup();
    safety_link_arm_update_trip_clear(&link);
    safety_note_pico_reboot_locked(&link);
    link.peer_version_known = true;
    base = s_stub_broadcast_count;
    (void)drive_one_diag_mask_and_service(&link, 1u, 0x0001u); /* DIAG seen with the Pico back: stamps the return */
    s_fake_tick_count += 100u;
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_SAFETY_LINK, true) == ESP_OK, "assert link");
    fake_time_advance_us((uint64_t)(SAFETY_FAULT_MIN_HOLD_MS + 1u) * 1000u);
    TEST_CHECK(safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_SAFETY_LINK, false) == ESP_OK, "release link");
    s_fake_tick_count += 500u;
    base = s_stub_broadcast_count;
    TEST_CHECK(drive_one_diag_mask_and_service(&link, SAFETY_LINK_TRIP_REASON_MAIN_FAULT, 0x0020u) == base,
               "SAFETY_LINK rise after the Pico returned closes the window");
}

static void test_fault_edge_uninitialized_link_refuses(void)
{
    TEST_SECTION("safety_link_get_fault_edges -- an uninitialized link refuses rather than "
                 "returning garbage, and still zeroes *out");

    SafetyLinkClass link = make_link(); // initialized left false
    safety_fault_edge_snapshot_t snap;
    memset(&snap, 0xAA, sizeof(snap)); // poison, so a leftover garbage read is visible

    TEST_CHECK(safety_link_get_fault_edges(&link, &snap) == ESP_ERR_INVALID_STATE,
               "an uninitialized link is refused with ESP_ERR_INVALID_STATE");
    TEST_CHECK(snap.count == 0, "out is zeroed even on refusal -- never left holding poison/garbage");
}

#include "test_safety_link_payload_golden.h"

int g_test_failures = 0;
int g_test_count = 0;

// SAFETYFX10 MED-1 / I-2: TRIP_EVENT-vs-DIAG order is arrival order (a bool), never an age comparison.
static void apply_trip_event_seq(SafetyLinkClass *link, uint8_t seq)
{
    uart_proto_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.length = SAFETY_LINK_TRIP_EVENT_FRAME_LEN;
    msg.payload[0] = SAFETY_CMD_TRIP_EVENT;
    msg.payload[1] = seq;
    msg.payload[2] = 1u;
    msg.rx_ms = (uint32_t)s_fake_tick_count;
    TEST_CHECK(safety_apply_trip_event(link, &msg) == true, "TRIP_EVENT frame applied");
}

static void test_safetyfx10_trip_event_after_diag_is_arrival_order(void)
{
    TEST_SECTION("SAFETYFX10 MED-1 -- trip_event_after_diag records arrival order: set by TRIP_EVENT, cleared by DIAG "
                 "and by a Pico reboot; immune to the 2^32 ms age aliasing");
    s_fake_tick_count = 0;
    g_th_note_calls = 0;
    SafetyLinkClass link = make_link();
    link.diag_reannounce_count = SAFETY_DIAG_REANNOUNCE_MAX;
    TEST_CHECK(!link.cached.trip_event_after_diag, "fresh link: flag clear");
    apply_diag_uptime(&link, 600000u);
    apply_trip_event_seq(&link, 1u);
    TEST_CHECK(link.cached.trip_event_after_diag, "TRIP_EVENT after a DIAG sets the flag");
    /* FD-05: a new trip hands exactly one entry to trip_history_note(); the resend copy does not. */
    TEST_CHECK(g_th_note_calls == 1u && g_th_last_note.pico_trip_seq == 1u && g_th_last_note.reason == 1u &&
                   g_th_last_note.boot_seq == 7u && g_th_last_note.zone == TRIP_HISTORY_ZONE_UNKNOWN,
               "FD-05: new TRIP_EVENT noted once with reason, trip_seq, boot_seq");
    apply_trip_event_seq(&link, 1u); /* resend copy of the same burst */
    TEST_CHECK(g_th_note_calls == 1u, "FD-05: resent TRIP_EVENT (same trip_seq) is not noted again");
    TEST_CHECK(link.cached.trip_event_after_diag, "a resend copy keeps the flag set");
    apply_diag_uptime(&link, 601000u);
    TEST_CHECK(!link.cached.trip_event_after_diag, "a DIAG after the event clears the flag");

    // I-2: same tick, both orders. Equal ages must not decide anything.
    apply_trip_event_seq(&link, 2u);
    apply_diag_uptime(&link, 602000u);
    TEST_CHECK(!link.cached.trip_event_after_diag, "same tick, event then DIAG: DIAG supersedes");
    apply_diag_uptime(&link, 603000u);
    apply_trip_event_seq(&link, 3u);
    TEST_CHECK(link.cached.trip_event_after_diag, "same tick, DIAG then event: event stands");

    // Pico reboot clears it together with trip_event_ever_received.
    safety_note_pico_reboot_locked(&link);
    TEST_CHECK(!link.cached.trip_event_after_diag && !link.cached.trip_event_ever_received,
               "Pico reboot clears the flag with trip_event_ever_received");

    // MED-1: event then DIAG at tick 0, then the ms counter aliases 2^32 later (modelled as tick 5): both ages read
    // 5 although the DIAG came after the event. The flag is what decides, and it is clear.
    s_fake_tick_count = 0;
    SafetyLinkClass l2 = make_link();
    l2.diag_reannounce_count = SAFETY_DIAG_REANNOUNCE_MAX;
    l2.initialized = true;
    apply_trip_event_seq(&l2, 1u);
    apply_diag_uptime(&l2, 600000u);
    s_fake_tick_count = 5;
    safety_link_status_t st;
    TEST_CHECK(safety_link_get_status(&l2, &st) == ESP_OK, "status read");
    TEST_CHECK(st.trip_event_age_ms == 5u && st.diag_frame_age_ms == 5u, "ages alias to equal values");
    TEST_CHECK(!st.trip_event_after_diag, "aliased equal ages: flag still says the DIAG came later");
    s_fake_tick_count = 0;
}

// REBOOTFX5 LOW-1: with a 10 ms tick the host can finally tell ticks from ms. Built as its own executable
// (-DportTICK_PERIOD_MS=10u -DKILN_TICK10_ONLY), see build_host_tests.ps1.
static void test_diag_frame_age_tick_period_10(void)
{
    TEST_SECTION("safety_link_get_status diag_frame_age_ms -- 10 ms tick period (REBOOTFX5 LOW-1)");
    TEST_CHECK(portTICK_PERIOD_MS == 10u, "this executable is built with a 10 ms tick period");
    TEST_CHECK(uart_proto_rx_stamp_ms(300u) == 3000u, "rx stamp helper multiplies by the tick period");
    SafetyLinkClass link = make_link();
    link.initialized = true;
    TickType_t saved_tick = s_fake_tick_count;
    s_fake_tick_count = 500u; /* 5000 ms */
    apply_diag_uptime_rx(&link, 1000u, uart_proto_rx_stamp_ms(300u)); /* received at 3000 ms */
    safety_link_status_t st;
    memset(&st, 0, sizeof(st));
    TEST_CHECK(safety_link_get_status(&link, &st) == ESP_OK, "status read");
    TEST_CHECK(st.diag_ever_received, "DIAG seen");
    TEST_CHECK(st.diag_frame_age_ms == 2000u, "DIAG age is 2000 ms (200 ticks x 10 ms)");
    s_fake_tick_count = saved_tick;
}

// REBOOTFX7 LOW-1: link up, no DIAG for 2^32 ms: the raw ms difference wraps back to a small value and must not
// read fresh. Modelled with period 1: read stale at 6000, then the clock wraps to 1000 (2^32 + 1000 ms).
static void test_diag_age_does_not_alias_fresh_after_2p32_ms(void)
{
    TEST_SECTION("diag_frame_age_ms saturates stale across the 2^32 ms alias (REBOOTFX7 LOW-1)");
    TickType_t saved_tick = s_fake_tick_count;
    s_fake_tick_count = 0;
    SafetyLinkClass link = make_link();
    link.initialized = true;
    apply_diag_uptime_rx(&link, 1000u, 0u);
    safety_link_status_t st;
    s_fake_tick_count = 1000;
    TEST_CHECK(safety_link_get_status(&link, &st) == ESP_OK && st.diag_frame_age_ms == 1000u, "fresh at 1000 ms");
    s_fake_tick_count = 6000;
    TEST_CHECK(safety_link_get_status(&link, &st) == ESP_OK && st.diag_frame_age_ms > SAFETY_LINK_DIAG_FRESH_MS,
               "stale at 6000 ms");
    s_fake_tick_count = 1000; /* clock advanced by 2^32 ms: wraps to the same value as the fresh read */
    TEST_CHECK(safety_link_get_status(&link, &st) == ESP_OK, "status read after wrap");
    TEST_CHECK(st.diag_frame_age_ms > SAFETY_LINK_DIAG_FRESH_MS, "wrapped age still reads stale");
    apply_diag_uptime_rx(&link, 2000u, 1000u);
    TEST_CHECK(safety_link_get_status(&link, &st) == ESP_OK && st.diag_frame_age_ms == 0u,
               "a new DIAG clears the latch and reads fresh");
    s_fake_tick_count = saved_tick;
}


// ---- LINKSIL (H2): the REAL ESP link health code (safety_update_health, the fault-source setter, the pin) against the REAL Pico guards (safety_guards.c) ----
// The ESP half is production code: safety_reset_stale_peer_info_if_link_down() + safety_update_health() + safety_link_service_pending_fault_deassert(), in the order safety_poll_task() runs them, every 500 ms,
// driving a fake GPIO. The Pico half is safety_guards_tick() once a second with S6a's input taken from that pin (debounced 200 ms like discrete_task) and link_up true (the ESP keeps polling the Pico).
// The Pico's quiet is modelled as "no status frame reaches the ESP for N seconds"; a restart also resets the guard state when the Pico returns and its FW_VERSION arrives 0.3 s after its first status.
#include "../../../SaftyFW/src/safety_guards.h"
typedef struct { uint32_t pin_high_ms_max; bool pin_ever_high; bool pico_tripped; int pico_reason; bool blocked_seen; bool blocked_at_end; uint32_t pin_first_high_ms; uint32_t blocked_first_ms; uint32_t sources_end; } ls_world_t;
static ls_world_t ls_run_world(uint32_t quiet_start_ms, uint32_t quiet_ms, bool restart, bool pico_alive_guard_input_trip, uint32_t total_ms, bool never_confirmed)
{
    ls_world_t w;
    memset(&w, 0, sizeof(w));
    fake_time_reset_all();
    fake_gpio_reset();
    s_fake_tick_count = 100000u; // never 0: ever_received/cached_tick compare against it
    SafetyLinkClass link = make_link();
    link.initialized = true;
    link.fault_on_link_loss = true;
    link.poll_period_ms = 500u;
    link.fault_io = 6;
    (void)hal_gpio_init_out(link.fault_io, false);
    safety_guard_state_t st;
    safety_guard_cfg_t cfg;
    memset(&st, 0, sizeof(st));
    memset(&cfg, 0, sizeof(cfg));
    safety_guards_reset(&st);
    cfg.tc_placement_valid = true;
    cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
    cfg.abs_max_temp_c = 1300.0f;
    uart_proto_message_t fw;
    memset(&fw, 0, sizeof(fw));
    fw.length = set_fw_version_frame(fw.payload, false, NULL, 0, NULL, 0, 7, 0, 0);
    bool pico_down_since_restart = false;
    uint32_t pin_high_ms = 0u;
    bool fw_pending = false;
    bool fw_requested_after_quiet = false;
    uint32_t fw_at_ms = 0u;
    uint32_t quiet_end_ms = quiet_start_ms + quiet_ms;
    uint32_t last_frame_ms = 0u;
    bool first_frame_done = false;
    for (uint32_t ms = 0; ms < total_ms; ms += 100u) {
        s_fake_tick_count += 100u;
        fake_time_advance_ms(100u);
        bool quiet = ms >= quiet_start_ms && ms < quiet_end_ms;
        if (restart && ms == quiet_end_ms) {
            safety_guards_reset(&st);
            pico_down_since_restart = false;
        }
        if (restart && quiet) {
            pico_down_since_restart = true;
        }
        // The Pico sends a status frame every 500 ms (first one at 0 ms); a quiet link drops them all.
        if ((ms % 500u) == 0u && !quiet) {
            if (!never_confirmed || ms >= 100000u) {
                link.ever_received = true;
                link.cached_tick = s_fake_tick_count;
                last_frame_ms = ms;
                if (!first_frame_done || (restart && ms == quiet_end_ms + (500u - (quiet_end_ms % 500u)) % 500u)) {
                    if (!first_frame_done) {
                        safety_apply_fw_version(&link, &fw); // the boot broadcast (and, after a restart, the burst 0.3 s after the first frame)
                    } else {
                        fw_pending = true;
                        fw_at_ms = ms + 300u;
                    }
                    first_frame_done = true;
                }
            }
        }
        (void)last_frame_ms;
        if (fw_pending && ms >= fw_at_ms) {
            safety_apply_fw_version(&link, &fw);
            fw_pending = false;
        }
        // A quiet-but-alive Pico (frames lost, no restart) answers the poll's version request the first time it can: 0.3 s after its first frame back.
        if (!restart && !quiet && !fw_requested_after_quiet && ms >= quiet_end_ms && quiet_ms > 0u) {
            fw_requested_after_quiet = true; /* the loop steps 100 ms; a quiet end between steps (2250 ms) must still count */
            fw_pending = true;
            fw_at_ms = ms + 300u;
        }
        if ((ms % 500u) == 0u) {
            safety_reset_stale_peer_info_if_link_down(&link);
            safety_update_health(&link);
        }
        safety_link_service_pending_fault_deassert(&link);
        bool pin = safety_link_fault_line_asserted(&link);
        TEST_CHECK(pin == (fake_gpio_current_level(link.fault_io) != 0), "the reported line level equals the physical fake pin");
        pin_high_ms = pin ? pin_high_ms + 100u : 0u;
        if (pin) {
            if (!w.pin_ever_high) w.pin_first_high_ms = ms;
            w.pin_ever_high = true;
        }
        if (pin_high_ms > w.pin_high_ms_max) w.pin_high_ms_max = pin_high_ms;
        bool blocked = relay_authority_on_blocked(&link, NULL);
        if (blocked && !w.blocked_seen && ms > 2000u) {
            w.blocked_seen = true;
            w.blocked_first_ms = ms;
        }
        if ((ms % 1000u) == 900u && !pico_down_since_restart) {
            safety_guard_input_t pi;
            memset(&pi, 0, sizeof(pi));
            pi.tc_valid = true; pi.tc_c = pico_alive_guard_input_trip ? 1340.0f : 25.0f; pi.cj_c = 25.0f;
            pi.context_valid = true; pi.zone_count = 1; pi.zone_ok[0] = true; pi.zone_c[0] = 25.0f;
            pi.nearest_zone_measured_c = 25.0f; pi.zone_hot_max_c = 25.0f; pi.zone_working_count = 1;
            pi.link_up = true; pi.dt_s = 1.0f;
            pi.main_fault_asserted = pin_high_ms >= 200u;
            if (safety_guards_tick(&st, &cfg, &pi) && !w.pico_tripped) {
                w.pico_tripped = true;
                w.pico_reason = (int)st.reason;
            }
        }
        w.blocked_at_end = blocked;
    }
    w.sources_end = safety_link_get_fault_sources(&link);
    return w;
}

static void test_linksil_quiet_link_does_not_trip_the_pico(void)
{
    TEST_SECTION("LINKSIL H2: 1, 1.8, 2.25, 5, 29 s of quiet: heat is blocked from 1.5 s but the isolated line stays low and the Pico does not trip S6a; 31 s: the line rises at 30 s and the Pico trips");
    static const uint32_t quiet_ms[] = {1000u, 1800u, 2250u, 5000u, 29000u};
    for (unsigned i = 0; i < sizeof(quiet_ms) / sizeof(quiet_ms[0]); i++) {
        ls_world_t w = ls_run_world(10000u, quiet_ms[i], false, false, 10000u + quiet_ms[i] + 12000u, false);
        printf("  quiet %u ms: pin ever high %d, Pico tripped %d, blocked seen %d (first %u ms), blocked at end %d, sources at end 0x%02X\n", (unsigned)quiet_ms[i], (int)w.pin_ever_high, (int)w.pico_tripped, (int)w.blocked_seen, (unsigned)w.blocked_first_ms, (int)w.blocked_at_end, (unsigned)w.sources_end);
        TEST_CHECK(!w.pin_ever_high, "the isolated fault line never rises for a quiet shorter than 30 s");
        TEST_CHECK(!w.pico_tripped, "the Pico does not trip (S6a) for a quiet shorter than 30 s");
        TEST_CHECK(w.blocked_seen == (quiet_ms[i] >= 1800u), "relay-on is blocked from 1.5 s of quiet (and not for 1 s)");
        TEST_CHECK(!w.blocked_at_end && w.sources_end == 0u, "everything is released again after the quiet (link up, version known)");
    }
    ls_world_t w31 = ls_run_world(10000u, 31000u, false, false, 10000u + 31000u + 3000u, false);
    printf("  quiet 31000 ms: pin first high at %u ms, Pico tripped %d reason %d\n", (unsigned)w31.pin_first_high_ms, (int)w31.pico_tripped, w31.pico_reason);
    TEST_CHECK(w31.pin_ever_high && w31.pin_first_high_ms >= 10000u + 29500u && w31.pin_first_high_ms <= 10000u + 31000u, "the line rises at about 30 s of quiet, not before");
    TEST_CHECK(w31.pico_tripped && w31.pico_reason == (int)SAFETY_TRIP_MAIN_FAULT, "the Pico trips S6a once the line has been up for the debounce time");
}

static void test_linksil_pico_restart_is_not_tripped_by_the_line(void)
{
    TEST_SECTION("LINKSIL H2: a Pico restart with 0.5, 2.25 and 5 s dead time: no line, no S6a trip, heat returns once the version is known again");
    static const uint32_t dead_ms[] = {500u, 2250u, 5000u};
    for (unsigned i = 0; i < sizeof(dead_ms) / sizeof(dead_ms[0]); i++) {
        ls_world_t w = ls_run_world(10000u, dead_ms[i], true, false, 10000u + dead_ms[i] + 12000u, false);
        printf("  restart %u ms: pin ever high %d, Pico tripped %d, blocked seen %d, blocked at end %d\n", (unsigned)dead_ms[i], (int)w.pin_ever_high, (int)w.pico_tripped, (int)w.blocked_seen, (int)w.blocked_at_end);
        TEST_CHECK(!w.pin_ever_high && !w.pico_tripped, "no fault line and no S6a trip across a Pico restart shorter than 30 s");
        TEST_CHECK(!w.blocked_at_end && w.sources_end == 0u, "heat is allowed again after the restart (link up, version known)");
    }
}

static void test_linksil_decide_limits(void)
{
    TEST_SECTION("LINKSIL H2: the deferral decision, edge by edge (frames fresh but the version lost: the same 30 s limit counts from the first lost second)");
    TEST_CHECK(safety_link_fault_line_deferred_decide(true, false, 100u, 0u), "fresh link, nothing degraded: deferred");
    TEST_CHECK(safety_link_fault_line_deferred_decide(true, false, 100u, 29999u), "version lost for 29.999 s on a fresh link: still deferred");
    TEST_CHECK(!safety_link_fault_line_deferred_decide(true, false, 100u, 30000u), "version lost for 30 s on a fresh link: the line follows the source bit");
    TEST_CHECK(safety_link_fault_line_deferred_decide(true, false, 29000u, 29000u), "29 s of silence: deferred");
    TEST_CHECK(!safety_link_fault_line_deferred_decide(true, false, 30001u, 100u), "silence past 30 s: not deferred whatever the timer says");
    TEST_CHECK(!safety_link_fault_line_deferred_decide(false, false, 100u, 0u), "never confirmed: not deferred");
    TEST_CHECK(!safety_link_fault_line_deferred_decide(true, true, 100u, 0u), "incompatible peer: not deferred");
}

static void test_linksil_unconfirmed_link_keeps_the_line(void)
{
    TEST_SECTION("LINKSIL H2: a link that was never confirmed this boot keeps the line asserted as before (the deferral only follows a link that was up)");
    ls_world_t w = ls_run_world(0u, 0u, false, false, 8000u, true);
    TEST_CHECK(w.pin_ever_high, "no Pico ever heard: the isolated line stays asserted");
}

static void test_linksil_real_trip_during_quiet(void)
{
    TEST_SECTION("LINKSIL H2: a real over-temperature (S1) on the Pico during a 20 s quiet trips by itself with the line low; the line does not matter for it");
    ls_world_t w = ls_run_world(10000u, 20000u, false, true, 32000u, false);
    TEST_CHECK(w.pico_tripped && w.pico_reason == (int)SAFETY_TRIP_OVERTEMP, "S1 trips on the Pico");
    TEST_CHECK(!w.pin_ever_high, "while the line stayed low (the ESP learns of the trip from the frames after the quiet)");
}

static void test_linksil_incompatible_peer_keeps_the_line(void)
{
    TEST_SECTION("LINKSIL H2: a peer whose version is known and incompatible keeps the line asserted (nothing about it resolves by waiting)");
    fake_time_reset_all();
    fake_gpio_reset();
    s_fake_tick_count = 100000u;
    SafetyLinkClass link = make_link();
    link.initialized = true; link.fault_on_link_loss = true; link.poll_period_ms = 500u; link.fault_io = 6;
    (void)hal_gpio_init_out(link.fault_io, false);
    link.ever_received = true; link.cached_tick = s_fake_tick_count;
    link.peer_version_known = true; link.peer_version_compatible = false;
    link.link_ever_confirmed = true;
    safety_update_health(&link);
    TEST_CHECK(safety_link_fault_line_asserted(&link), "known incompatible version: line asserted at once");
}


static void test_estopwire_get_estop_input(void)
{
    TEST_SECTION("ESTOPWIRE: safety_link_get_estop_input reports the debounced input only while the link is up");
    SafetyLinkClass link = boot_clear_test_setup();
    link.ever_received = true;
    link.cached_tick = s_fake_tick_count;
    link.cached.flags |= SAFETY_FLAG_ESTOP;
    bool up = false, pressed = false;
    TEST_CHECK(safety_link_get_estop_input(&link, &up, &pressed) == ESP_OK && up && pressed, "link up, flag set: pressed");
    link.cached.flags &= (uint8_t)~SAFETY_FLAG_ESTOP;
    TEST_CHECK(safety_link_get_estop_input(&link, &up, &pressed) == ESP_OK && up && !pressed, "flag clear: not pressed");
    link.cached.flags |= SAFETY_FLAG_ESTOP;
    link.cached_tick = s_fake_tick_count - 60000u;
    TEST_CHECK(safety_link_get_estop_input(&link, &up, &pressed) == ESP_OK && !up && !pressed,
               "link stale: link down, and a stale pressed flag is not reported as pressed");
}

/* ESTOPWIRE M1/M4: the real per-pass service (safety_poll_service_recapture_then_estop_seen, the one call the loop makes)
 * and the real posted job, with the flash worker's single post slot modelled by the stub. */
static SafetyLinkClass estopwire_link(bool pressed)
{
    SafetyLinkClass link = boot_clear_test_setup();
    link.ever_received = true;
    link.cached_tick = s_fake_tick_count;
    if (pressed) { link.cached.flags |= SAFETY_FLAG_ESTOP; } else { link.cached.flags &= (uint8_t)~SAFETY_FLAG_ESTOP; }
    return link;
}

static void estopwire_reset(void)
{
    s_fake_estop_seen_owed = false; s_fake_estop_note_calls = 0; s_fake_estop_write_calls = 0;
    s_fake_estop_write_result = ESP_OK; s_stub_posted_fn = NULL; s_stub_autosave_calls = 0;
    s_stub_recapture_pending = false; s_stub_cfg_store_has_data = true; s_stub_standing_diverged_latched = false;
    s_stub_refresh_owed = false; s_stub_refresh_failed = false; s_stub_restore_in_flight = false;
    s_fake_tick_count += 1000000u; /* far past any throttle or backoff left by an earlier test */
}

static void test_estopwire_poll_pass_records_and_posts(void)
{
    TEST_SECTION("ESTOPWIRE M1: the poll pass feeds the input to the recorder and posts the write to the flash worker");
    estopwire_reset();
    SafetyLinkClass link = estopwire_link(true);
    safety_poll_service_recapture_then_estop_seen(&link);
    TEST_CHECK(s_fake_estop_note_calls == 1 && s_fake_estop_note_last_up && s_fake_estop_note_last_pressed,
               "one pass hands the link's up/pressed view to estop_verification_note_input");
    TEST_CHECK(s_stub_posted_fn != NULL, "a write owed is posted to the flash worker");
    TEST_CHECK(s_fake_estop_write_calls == 0, "the poll task itself never writes flash");
    stub_run_posted_job_as_the_worker_would();
    TEST_CHECK(s_fake_estop_write_calls == 1 && !s_fake_estop_seen_owed, "the posted job writes the record, on the worker");
    TEST_CHECK(s_stub_autosave_calls == 0, "a seen-only job never runs the recapture autosave (no recapture was asked for)");
    /* and the loop really calls that one function */
    char path[600];
    snprintf(path, sizeof(path), "%s", __FILE__);
    char *slash = strrchr(path, '/');
    char *bslash = strrchr(path, '\\');
    if (bslash && (!slash || bslash > slash)) { slash = bslash; }
    if (slash) { snprintf(slash + 1, sizeof(path) - (size_t)(slash + 1 - path), "%s", "../drivers/safety/safety_link_poll.c"); }
    FILE *fp = fopen(path, "rb");
    TEST_CHECK(fp != NULL, "source file readable for the loop pin");
    if (fp) {
        static char src[400000];
        size_t n = fread(src, 1, sizeof(src) - 1, fp); src[n] = 0; fclose(fp);
        const char *loop = strstr(src, "while (true) {\n        uint16_t period = 0;");
        if (!loop) { loop = strstr(src, "while (true) {\r\n        uint16_t period = 0;"); }
        TEST_CHECK(loop && strstr(loop, "safety_poll_service_recapture_then_estop_seen(link);") != NULL,
                   "safety_poll_task's loop calls the recapture-then-estop pass");
    }
}

static void test_estopwire_both_wanted_recapture_goes_first(void)
{
    TEST_SECTION("ESTOPWIRE M4: recapture and the seen write both wanted: one job, recapture first, neither starved");
    estopwire_reset();
    SafetyLinkClass link = estopwire_link(true);
    /* a seen-only job is already in the slot when the recapture becomes due */
    safety_poll_service_recapture_then_estop_seen(&link);
    TEST_CHECK(s_stub_posted_fn != NULL, "seen post took the slot");
    s_stub_recapture_pending = true;
    s_fake_tick_count += 6000u;
    safety_poll_service_recapture_then_estop_seen(&link); /* recapture post is refused: the slot is full */
    stub_run_posted_job_as_the_worker_would();
    TEST_CHECK(s_stub_autosave_calls == 1, "the refused recapture post did not lose its request: the job still ran the recapture");
    TEST_CHECK(s_fake_estop_write_calls == 1, "and the same job wrote the seen record");
    /* both owed in one pass: the recapture post is made first and the job does both */
    estopwire_reset();
    link = estopwire_link(true);
    s_stub_recapture_pending = true;
    safety_poll_service_recapture_then_estop_seen(&link);
    stub_run_posted_job_as_the_worker_would();
    TEST_CHECK(s_stub_autosave_calls == 1 && s_fake_estop_write_calls == 1, "both wanted in one pass: one job does the recapture and the write");
}

static void test_estopwire_failed_write_backs_off_60_s(void)
{
    TEST_SECTION("ESTOPWIRE M4: a failing seen write waits 60 s before the next try");
    estopwire_reset();
    SafetyLinkClass link = estopwire_link(true);
    s_fake_estop_write_result = ESP_FAIL;
    safety_poll_service_recapture_then_estop_seen(&link);
    stub_run_posted_job_as_the_worker_would();
    TEST_CHECK(s_fake_estop_write_calls == 1 && s_fake_estop_seen_owed, "first try fails and stays owed");
    for (int i = 0; i < 20; i++) {
        s_fake_tick_count += 500u; /* about twice a second, ten seconds in all */
        safety_poll_service_recapture_then_estop_seen(&link);
    }
    TEST_CHECK(s_stub_posted_fn == NULL, "no retry is posted within the 60 s");
    s_fake_tick_count += 45000u;
    safety_poll_service_recapture_then_estop_seen(&link);
    TEST_CHECK(s_stub_posted_fn == NULL, "still none at 55 s (inside the wait)");
    s_fake_tick_count += 6000u;
    safety_poll_service_recapture_then_estop_seen(&link);
    TEST_CHECK(s_stub_posted_fn != NULL, "after 60 s the next try is posted");
    s_fake_estop_write_result = ESP_OK;
    stub_run_posted_job_as_the_worker_would();
    TEST_CHECK(s_fake_estop_write_calls == 2 && !s_fake_estop_seen_owed, "and succeeds");
    /* a recapture job during the wait does not retry the write early */
    estopwire_reset();
    link = estopwire_link(true);
    s_fake_estop_write_result = ESP_FAIL;
    safety_poll_service_recapture_then_estop_seen(&link);
    stub_run_posted_job_as_the_worker_would();
    s_stub_recapture_pending = true;
    s_fake_tick_count += 6000u;
    safety_poll_service_recapture_then_estop_seen(&link);
    stub_run_posted_job_as_the_worker_would();
    TEST_CHECK(s_stub_autosave_calls == 1 && s_fake_estop_write_calls == 1, "a recapture job inside the wait still runs and does not retry the write");
    s_fake_estop_write_result = ESP_OK;
    s_fake_estop_seen_owed = false;
}

static void test_linksil_clear_trip_with_estop_pressed_says_so(void)
{
    TEST_SECTION("LINKSIL L5: Clear Trip while the E-stop input is still pressed is refused with its own answer, not ok");
    SafetyLinkClass link = boot_clear_test_setup();
    m4_apply_diag(&link, SAFETY_LINK_DIAG_FRAME_LEN_V2, 0x2Bu, true);
    link.cached.flags |= SAFETY_FLAG_ESTOP;
    link.ever_received = true;
    link.cached_tick = s_fake_tick_count;
    unsigned base = s_stub_broadcast_count;
    TEST_CHECK(safety_link_send_clear_trip(&link) == SAFETY_LINK_CLEAR_REFUSED_ESTOP, "E-stop pressed: refused with the E-stop answer");
    TEST_CHECK(s_stub_broadcast_count == base, "and nothing is sent");
    link.cached.flags &= (uint8_t)~SAFETY_FLAG_ESTOP;
    TEST_CHECK(safety_link_send_clear_trip(&link) == ESP_OK, "E-stop released: the clear sends");
}

static void test_linksil_start_names_version_mismatch_and_missing_commissioning(void)
{
    TEST_SECTION("LINKSIL L6 / L8: a start names an incompatible Pico version, and a Pico that reports its commissioning incomplete");
    SafetyLinkClass link = boot_clear_test_setup();
    link.fault_on_link_loss = true;
    link.peer_version_known = true;
    link.peer_version_compatible = false;
    link.peer_protocol_version = 11u;
    (void)safety_link_set_fault_source(&link, SAFETY_FAULT_SRC_SAFETY_LINK, true);
    char err[160];
    memset(err, 0, sizeof(err));
    TEST_CHECK(relay_authority_start_blocked(&link, err, sizeof(err), "a firing cannot start"), "a start on an incompatible Pico is refused");
    TEST_CHECK(strstr(err, "does not match") != NULL && strstr(err, "version 11") != NULL, "L6: the refusal names the version mismatch");
    // L8: a compatible, fresh, untripped Pico whose DIAG says the commissioning is incomplete.
    SafetyLinkClass l2 = make_link();
    l2.initialized = true;
    l2.poll_period_ms = 500u;
    l2.ever_received = true;
    l2.cached_tick = s_fake_tick_count;
    l2.peer_version_known = true;
    l2.peer_version_compatible = true;
    uart_proto_message_t diag;
    memset(&diag, 0, sizeof(diag));
    diag.rx_ms = (uint32_t)s_fake_tick_count;
    set_diag_frame(diag.payload, 0, SAFETY_LINK_DIAG_STATE_ARMED);
    diag.payload[25] |= SAFETY_LINK_DIAG_FLAG_CALIBRATION_MISSING;
    diag.length = SAFETY_LINK_DIAG_FRAME_LEN;
    (void)safety_apply_diag(&l2, &diag);
    memset(err, 0, sizeof(err));
    bool refused = relay_authority_start_blocked(&l2, err, sizeof(err), "a firing cannot start");
    TEST_CHECK(refused && strstr(err, "not fully commissioned") != NULL, "L8: an incomplete commissioning is named at the start");
}

static void test_linksil_commit_notes_set_the_follow_ups(void)
{
    TEST_SECTION("LINKSIL M2: an ACKed commit asks for the Pico's version once; an unconfirmed save is owed a read-back");
    SafetyLinkClass link = make_link();
    link.initialized = true;
    TEST_CHECK(!link.fw_version_refresh_pending && !link.cfg_readback_owed, "nothing owed at the start");
    safety_link_note_commit_acked(&link);
    TEST_CHECK(link.fw_version_refresh_pending && !link.cfg_readback_owed, "an ACKed commit owes a FW_VERSION request only");
    link.fw_version_refresh_pending = false;
    safety_link_note_cfg_readback_owed(&link);
    TEST_CHECK(link.fw_version_refresh_pending && link.cfg_readback_owed, "an unconfirmed save owes the read-back and a FW_VERSION request");
}

static void test_linksil_review_backoff_version_readback(void)
{
    TEST_SECTION("LINKSIL review H2/M3/L5: no poll back-off once the Pico was confirmed; the version request repeats until answered; the read-back runs at most once a second");
    SafetyLinkClass link = make_link();
    link.initialized = true;
    link.poll_period_ms = 500u;
    /* production order: the streak climbs miss by miss (safety_poll_task), the sleep extra is asked each pass */
    bool never_extra = false;
    for (unsigned streak = 1; streak <= 6u; streak++) {
        link.no_reply_streak = streak;
        uint32_t extra = safety_link_backoff_extra_ms(link.poll_period_ms, (uint8_t)link.no_reply_streak, link.link_ever_confirmed);
        if (streak >= 3u && extra > 0u) never_extra = true;
        TEST_CHECK(extra <= SAFETY_LINK_BACKOFF_MAX_EXTRA_MS, "the stretch stays capped before the peer was ever seen");
    }
    TEST_CHECK(never_extra, "a Pico that was never seen is still polled with the old back-off");
    safety_link_note_peer_confirmed(&link);
    for (unsigned streak = 0; streak <= 12u; streak++) {
        TEST_CHECK(safety_link_backoff_extra_ms(link.poll_period_ms, (uint8_t)streak, link.link_ever_confirmed) == 0u, "once confirmed, the loop is never stretched, whatever the streak");
    }
    /* M3: the request is repeated until a FW_VERSION frame is applied */
    uart_proto_message_t fw;
    memset(&fw, 0, sizeof(fw));
    fw.length = set_fw_version_frame(fw.payload, false, NULL, 0, NULL, 0, 7, 0, 0);
    safety_link_note_commit_acked(&link);
    uint32_t before = link.fw_version_rx_count;
    safety_link_fw_refresh_settle(&link, before); /* the request went out, the reply was lost */
    TEST_CHECK(link.fw_version_refresh_pending, "M3: a lost reply leaves the request pending");
    safety_link_fw_refresh_settle(&link, before);
    TEST_CHECK(link.fw_version_refresh_pending, "M3: still pending on the next pass");
    safety_apply_fw_version(&link, &fw);
    safety_link_fw_refresh_settle(&link, before);
    TEST_CHECK(!link.fw_version_refresh_pending, "M3: a FW_VERSION frame since the request settles it");
    /* L5 */
    fake_time_reset_all();
    s_fake_tick_count = 100000u;
    TEST_CHECK(safety_link_readback_try_due(&link), "L5: the first try is due at once");
    TEST_CHECK(!safety_link_readback_try_due(&link), "L5: not again in the same instant");
    s_fake_tick_count += 999u;
    TEST_CHECK(!safety_link_readback_try_due(&link), "L5: not after 999 ms");
    s_fake_tick_count += 1u;
    TEST_CHECK(safety_link_readback_try_due(&link), "L5: due again after 1 s, no limit in number");
    for (int i = 0; i < 50; i++) { s_fake_tick_count += 1000u; TEST_CHECK(safety_link_readback_try_due(&link), "L5: there is no cap on the number of tries"); }
}

/* The REAL safety_poll_task() loop on a 1 ms clock against a modelled Pico (status every 500 ms that no request triggers, FW_VERSION 20 ms after a request).
 * The other LINKSIL tests call the health code at a fixed 500 ms and the helpers by hand; only this one sees how long a pass really takes. Left by longjmp once the time is up. */
#include <setjmp.h>
typedef struct { uint32_t from_ms, to_ms; bool restart; } pl_quiet_t; /* the Pico is not heard in [from, to) */
static struct {
    SafetyLinkClass link; jmp_buf done;
    uint32_t t, total, next_status, fw_at, last_send, max_send_gap, sends, fw_requests, drop_fw_replies;
    pl_quiet_t q[4]; int nq;
    bool confirmed, confirmed_at_send;
    uint32_t last_frame, allowed_ms, allowed_unconfirmed_ms, first_allowed, blocked_latency_max, back_latency_max, pin_high_at, quiet_end;
    bool was_quiet, was_allowed;
} s_pl;
static bool pl_quiet(uint32_t t) { for (int i = 0; i < s_pl.nq; i++) if (t >= s_pl.q[i].from_ms && t < s_pl.q[i].to_ms) return true; return false; }
static void pl_step(void)
{
    s_pl.t++; s_fake_tick_count++; fake_time_advance_ms(1u);
    const bool quiet = pl_quiet(s_pl.t);
    const bool allowed = !relay_authority_on_blocked(&s_pl.link, NULL);
    if (allowed) {
        s_pl.allowed_ms++;
        if (!s_pl.first_allowed) s_pl.first_allowed = s_pl.t;
        if (!s_pl.confirmed) s_pl.allowed_unconfirmed_ms++;
    }
    if (s_pl.was_quiet && !quiet) s_pl.quiet_end = s_pl.t;
    if (quiet && s_pl.was_allowed && !allowed && s_pl.last_frame) { uint32_t d = s_pl.t - s_pl.last_frame; if (d > s_pl.blocked_latency_max) s_pl.blocked_latency_max = d; }
    if (!quiet && !s_pl.was_allowed && allowed && s_pl.quiet_end) { uint32_t d = s_pl.t - s_pl.quiet_end; if (d > s_pl.back_latency_max) s_pl.back_latency_max = d; }
    if (s_pl.confirmed && quiet && allowed && s_pl.t - s_pl.last_frame > s_pl.blocked_latency_max) s_pl.blocked_latency_max = s_pl.t - s_pl.last_frame;
    if (s_pl.confirmed && !s_pl.pin_high_at && safety_link_fault_line_asserted(&s_pl.link)) s_pl.pin_high_at = s_pl.t;
    s_pl.was_quiet = quiet; s_pl.was_allowed = allowed;
    if (s_pl.t >= s_pl.total) longjmp(s_pl.done, 1);
}
static void pl_delay(uint32_t ms) { while (ms--) pl_step(); }
static bool pl_due(uart_proto_message_t *m)
{
    memset(m, 0, sizeof(*m)); m->rx_ms = (uint32_t)s_fake_tick_count;
    if (s_pl.fw_at && s_pl.t >= s_pl.fw_at) {
        s_pl.fw_at = 0u;
        if (!pl_quiet(s_pl.t)) {
            if (s_pl.drop_fw_replies) { s_pl.drop_fw_replies--; return false; }
            m->length = set_fw_version_frame(m->payload, false, NULL, 0, NULL, 0, 7, 0, 0); s_pl.confirmed = true; s_pl.last_frame = s_pl.last_frame ? s_pl.last_frame : s_pl.t; return true;
        }
    }
    while (s_pl.t >= s_pl.next_status) {
        const uint32_t at = s_pl.next_status; s_pl.next_status += 503u; /* the Pico's own clock drifts against ours */
        if (pl_quiet(at)) continue;
        set_status_frame(m->payload, (uint8_t)SAFETY_FLAG_TEMP_VALID, 25.0f, 24.0f, 0, 0.0f, 0.0f, 0.0f);
        m->length = SAFETY_LINK_STATUS_FRAME_LEN_V1; s_pl.last_frame = at; return true;
    }
    return false;
}
static esp_err_t pl_receive(uart_proto_message_t *m, uint32_t wait_ms)
{
    for (uint32_t w = 0;; w++) { if (pl_due(m)) return ESP_OK; if (w >= wait_ms) return ESP_ERR_TIMEOUT; pl_step(); }
}
static void pl_sent(const uint8_t *p, size_t n)
{
    if (n == 1u && p[0] == SAFETY_CMD_GET_STATUS) {
        if (s_pl.last_send && s_pl.t - s_pl.last_send > s_pl.max_send_gap && s_pl.confirmed_at_send) s_pl.max_send_gap = s_pl.t - s_pl.last_send;
        s_pl.last_send = s_pl.t; s_pl.confirmed_at_send = s_pl.link.link_ever_confirmed; s_pl.sends++;
    }
    if (n == 1u && p[0] == SAFETY_CMD_FW_VERSION) { s_pl.fw_requests++; if (!pl_quiet(s_pl.t)) s_pl.fw_at = s_pl.t + 20u; }
}
static void pl_run(uint32_t total, uint32_t phase, const pl_quiet_t *q, int nq, void (*prep)(SafetyLinkClass *))
{
    memset(&s_pl, 0, sizeof(s_pl));
    fake_time_reset_all(); fake_gpio_reset(); fake_inbox_reset();
    s_fake_tick_count = 100000u;
    s_pl.link = make_link();
    s_pl.link.initialized = true; s_pl.link.fault_on_link_loss = true; s_pl.link.poll_period_ms = 500u; s_pl.link.fault_io = 6;
    (void)hal_gpio_init_out(s_pl.link.fault_io, false);
    s_pl.total = total; s_pl.next_status = 1u + phase; s_pl.nq = nq; memcpy(s_pl.q, q, (size_t)nq * sizeof(q[0]));
    (void)safety_link_set_fault_source(&s_pl.link, SAFETY_FAULT_SRC_SAFETY_LINK, true); /* safety_link_start() does the same before the task runs */
    if (prep) prep(&s_pl.link);
    s_pl_receive = pl_receive; s_pl_sent = pl_sent; s_pl_delay = pl_delay;
    if (setjmp(s_pl.done) == 0) safety_poll_task(&s_pl.link);
    s_pl_receive = NULL; s_pl_sent = NULL; s_pl_delay = NULL;
}
static void test_linksil_poll_loop_real_timing(void)
{
    TEST_SECTION("LINKSIL H2: the real poll loop: once confirmed, heat is blocked about 1.5 s after the last frame, also at the second loss and after a restart; the line rises at 30 s; a Pico never confirmed allows no heat");
    uint32_t block = 0, back = 0, gap = 0; bool pin = false;
    for (uint32_t phase = 0; phase < 500u; phase += 37u) {
        static const pl_quiet_t q[] = { {20000u, 45000u, false}, {60000u, 62250u, true}, {80000u, 108500u, false} };
        pl_run(130000u, phase, q, 3, NULL);
        TEST_CHECK(s_pl.allowed_unconfirmed_ms == 0u && s_pl.first_allowed > 0u, "no heat before the first FW_VERSION, heat after it");
        if (s_pl.blocked_latency_max > block) block = s_pl.blocked_latency_max;
        if (s_pl.back_latency_max > back) back = s_pl.back_latency_max;
        if (s_pl.max_send_gap > gap) gap = s_pl.max_send_gap;
        pin = pin || s_pl.pin_high_at != 0u;
    }
    printf("  poll loop: blocked at most %u ms after the last frame, heat back at most %u ms after the quiet, longest gap between polls %u ms, line raised %d\n", block, back, gap, (int)pin);
    TEST_CHECK(block <= 2200u, "heat is blocked at most 2.2 s after the last frame, in every phase and at every loss");
    TEST_CHECK(back <= 1600u, "heat is allowed again at most 1.6 s after the quiet ends");
    TEST_CHECK(gap <= 700u, "a confirmed Pico is polled about twice a second also while it is silent");
    TEST_CHECK(!pin, "no quiet under 30 s raises the line");
    uint32_t lo = 0xFFFFFFFFu, hi = 0;
    for (uint32_t phase = 0; phase < 500u; phase += 37u) {
        static const pl_quiet_t q[] = { {20000u, 200000u, false} };
        pl_run(60000u, phase, q, 1, NULL);
        const uint32_t d = s_pl.pin_high_at ? s_pl.pin_high_at - s_pl.last_frame : 0u;
        if (d < lo) lo = d;
        if (d > hi) hi = d;
    }
    printf("  poll loop: silent for good: line raised %u to %u ms after the last frame\n", lo, hi);
    TEST_CHECK(lo >= 29500u && hi <= 31000u, "silent for good: the line rises about 30 s after the last frame");
    static const pl_quiet_t never[] = { {0u, 0xFFFFFFFFu, false} };
    pl_run(300000u, 0u, never, 1, NULL);
    printf("  poll loop: never heard: %u polls in 300 s, heat allowed for %u ms, line %d\n", s_pl.sends, s_pl.allowed_ms, (int)safety_link_fault_line_asserted(&s_pl.link));
    TEST_CHECK(s_pl.allowed_ms == 0u && safety_link_fault_line_asserted(&s_pl.link), "a Pico never heard this boot: no heat at any time, line up");
    TEST_CHECK(s_pl.sends < 100u, "and it is polled with the old back-off");
    static const pl_quiet_t late[] = { {0u, 60000u, false}, {90000u, 100000u, false} };
    pl_run(130000u, 0u, late, 2, NULL);
    printf("  poll loop: first heard at 60 s: heat from %u ms, blocked %u ms after the last frame at the later loss\n", s_pl.first_allowed, s_pl.blocked_latency_max);
    TEST_CHECK(s_pl.allowed_unconfirmed_ms == 0u && s_pl.first_allowed > 60000u && s_pl.first_allowed < 67000u, "fitted late: heat only after its version, within one stretched pass");
    TEST_CHECK(s_pl.blocked_latency_max <= 2200u, "and a loss after that is seen without a stretch");
}
static void pl_prep_refresh(SafetyLinkClass *l) { l->fw_version_refresh_pending = true; }
static void test_linksil_poll_loop_repeats_version_request(void)
{
    TEST_SECTION("LINKSIL M3: the real poll loop repeats the version request while the reply is lost and stops once it arrived");
    static const pl_quiet_t none[] = { {0u, 0u, false} };
    pl_run(5000u, 0u, none, 1, NULL);
    const uint32_t healthy = s_pl.fw_requests;
    pl_run(5000u, 0u, none, 1, pl_prep_refresh);
    TEST_CHECK(!s_pl.link.fw_version_refresh_pending, "answered: nothing pending");
    /* the version is known, a commit asks for a refresh and the first three replies are lost */
    memset(&s_pl, 0, sizeof(s_pl));
    fake_time_reset_all(); fake_gpio_reset(); s_fake_tick_count = 100000u;
    s_pl.link = make_link(); s_pl.link.initialized = true; s_pl.link.fault_on_link_loss = true; s_pl.link.poll_period_ms = 500u; s_pl.link.fault_io = 6;
    s_pl.link.peer_version_known = s_pl.link.peer_version_compatible = true; s_pl.link.ever_received = true; s_pl.link.cached_tick = s_fake_tick_count;
    safety_link_note_commit_acked(&s_pl.link);
    s_pl.total = 8000u; s_pl.next_status = 1u; s_pl.drop_fw_replies = 3u;
    s_pl_receive = pl_receive; s_pl_sent = pl_sent; s_pl_delay = pl_delay;
    if (setjmp(s_pl.done) == 0) safety_poll_task(&s_pl.link);
    s_pl_receive = NULL; s_pl_sent = NULL; s_pl_delay = NULL;
    printf("  poll loop: version requests: healthy boot %u, after a commit with three lost replies %u\n", healthy, s_pl.fw_requests);
    TEST_CHECK(s_pl.fw_requests >= 4u && s_pl.fw_requests <= 6u && !s_pl.link.fw_version_refresh_pending, "three lost replies: asked again each pass, then no more");
}

int main(void)
{
#ifdef KILN_TICK10_ONLY
    test_diag_frame_age_tick_period_10();
    return g_test_failures > 0 ? 1 : 0;
#endif
    TEST_SECTION("safety_link.c host build -- safety_apply_status() / safety_link_versions_compatible()");

    test_apply_status_accepts_v1_and_v2_lengths();
    test_apply_power_accepts_v1_and_v2_lengths_and_gates_counts_on_flag();
    test_power_energy_cached_and_gated_on_link_and_freshness();
    test_apply_status_v3_borrowed();
    test_apply_status_v3_tc_config_reasserted();
    test_apply_status_v3_active_slot();
    test_context_zone_blocks_a4_b4();
    test_context_zone_setpoint_is_own_wp6b();
    test_context_s2_cool_floor_wiring();
    test_context_zone_blocks_review_lows();
    test_context_step_relay_not_reported();
    test_safety_tc_is_separate_physical_sensor_predicate();
    test_apply_status_temp_valid_flag_is_sole_authority();
    test_apply_status_ignores_peer_link_up_and_fault_bits();
    test_k4_edge_counting_off_on_on_off_counts_two();
    test_k4_edge_counting_first_frame_counts_zero();
    test_pico_boot_id_change_logs_once();
    test_k4_edge_counting_boot_id_change_counts_zero();
    test_pico_reboot_detected_by_uptime_regression();
    test_pico_uptime_uses_receive_time_not_drain_time();
    test_safetyfx10_trip_event_after_diag_is_arrival_order();
    test_stalled_inbox_fw_version_does_not_double_count_reboot();
    test_diag_frame_age_uses_receive_time();
    test_diag_age_does_not_alias_fresh_after_2p32_ms();
    test_rx_ms_units_pinned_at_uptime_consumer();
    test_fw_version_unknown_before_any_frame_arrives();
    test_fw_version_known_and_dirty_roundtrips();
    test_fw_version_frame_too_short_for_min_compatible_leaves_peer_unknown();
    test_fw_version_max_length_commit_and_datetime_no_truncation();
    test_fw_version_parse_matches_commonfw_codec();
    test_fw_version_oversized_commit_len_is_capped();
    test_versions_compatible_is_two_sided();
    test_rollback_result_late_frame_is_stashed_not_dropped();
    test_rollback_result_frame_is_not_stashed_when_someone_is_waiting();
    test_param_frame_5_byte_found_zero_is_stashed();
    test_param_frame_9_byte_found_one_f32_is_stashed();
    test_param_frame_4_byte_too_short_is_not_stashed();
    test_param_frame_10_byte_too_long_is_not_stashed();
    test_get_param_drops_reply_with_mismatched_param_id();
    test_get_param_succeeds_with_matching_param_id();
    test_get_param_survives_a_leading_unrelated_frame();
    test_get_param_no_reply_reports_timeout();
    test_get_stack_margin_survives_a_leading_unrelated_frame();
    test_stale_reset_leaves_flags_alone_while_link_is_up();
    test_stale_reset_clears_flags_once_link_is_observed_down();
    test_stale_reset_slow_poll_one_missed_reply_keeps_boot_id();
    test_stale_reset_never_received_is_also_down();
    test_stale_reset_then_reapply_recovers_after_reconnect();
    test_link_blip_same_boot_id_is_not_a_reboot();
    test_first_boot_id_after_esp_boot_is_not_a_reboot();
    test_dispatch_has_a_case_for_every_frame_each_compatible_version_can_send();
    test_frames_gated_above_a_version_are_not_expected_from_that_peer();
    test_update_in_progress_does_not_relax_link_loss_block();
    test_link_loss_during_update_denies_heat_end_to_end();
    test_link_reply_us_records_a_matched_exchange();
    test_link_reply_us_not_recorded_when_nothing_answers();
    test_fault_hold_immediate_deassert_stays_high_until_hold_elapses();
    test_fault_hold_reassert_during_hold_cancels_pending_deassert();
    test_fault_hold_deassert_after_hold_elapsed_is_immediate();
    test_fault_hold_is_independent_per_bit();
    test_exchange_timeout_is_reported_even_when_link_reads_up();
    test_recapture_cannot_stall_the_heartbeat_task();
    test_recapture_not_posted_while_cache_unfetched();
    test_refresh_owed_posts_despite_standing_divergence();

    test_fault_edge_records_a_single_transition();
    test_fault_edge_no_op_set_does_not_record();
    test_fault_edge_multi_bit_assert_reports_lowest_first_set_bit();
    test_fault_edge_ring_wraps_and_keeps_oldest_to_newest_order();
    test_fault_edge_uninitialized_link_refuses();

    test_m4_clear_trip_echoes_diag_trip_seq();
    test_boot_clear_refused_then_retried_succeeds();
    test_boot_clear_stops_after_own_fault_source_rises();
    test_update_clear_arms_and_clears_only_exact_s6a();
    test_update_clear_attribution_and_slow_return();
    test_update_clear_safety_link_rise_before_return_tolerated();
    test_low1_pico_reboot_forgets_cached_diag_trip_seq();
    test_low2_boot_clear_waits_for_trip_seq_diag_on_v17_peer();
    test_diag_reannounce_is_bounded();
    test_v3_diag_caches_boot_id_and_clear_is_bound();
    test_wp3_low1_reboot_counted_once_across_30_then_32_byte_diag();
    test_tripfx3_lowa_second_quick_reboot_within_note_window_counted();
    test_tripfx4_low2_diag_age_through_get_status_and_reboot_clear();
    test_wp3_info5_test_trip_result_counted_in_stats();
    test_send_test_trip();
    test_el01_local_freshness_uses_diag_age_not_status_age();
    test_low4_link_down_invalidates_uptime_baseline();
    test_reboot_counted_once_diag_before_fw_version();
    test_reboot_counted_once_per_diag_all_signals();
    test_long_outage_repeat_boot_id_reboot_detected();
    test_boot_clear_persistent_refusal_gives_up_after_bound();
    test_boot_clear_never_fires_for_a_non_s6a_trip();
    test_set_param_clamps_i_present_a();
    test_linksil_quiet_link_does_not_trip_the_pico();
    test_linksil_pico_restart_is_not_tripped_by_the_line();
    test_linksil_decide_limits();
    test_linksil_unconfirmed_link_keeps_the_line();
    test_linksil_real_trip_during_quiet();
    test_linksil_incompatible_peer_keeps_the_line();
    test_estopwire_get_estop_input();
    test_estopwire_poll_pass_records_and_posts();
    test_estopwire_both_wanted_recapture_goes_first();
    test_estopwire_failed_write_backs_off_60_s();
    test_linksil_clear_trip_with_estop_pressed_says_so();
    test_linksil_start_names_version_mismatch_and_missing_commissioning();
    test_linksil_commit_notes_set_the_follow_ups();
    test_linksil_review_backoff_version_readback();
    test_linksil_poll_loop_real_timing();
    test_linksil_poll_loop_repeats_version_request();
    run_golden_payload_tests();

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures > 0 ? 1 : 0;
}
