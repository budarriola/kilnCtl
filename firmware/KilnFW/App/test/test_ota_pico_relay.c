// test_ota_pico_relay.c -- host test for ota_pico_relay.c's state machine.
//
// docs/PICO_AUTO_UPDATE.md used to flag this: "ota_pico_relay.c's own
// state machine has no host test today (only its terminal-state recognition
// is exercised indirectly)." This closes that gap.
//
// Convention: #include the real .c file directly (same as test_ota_http.c,
// test_dashboard_status_http.c, test_safety_link_compile.c), so this
// executable gets its own private stub directory
// (test/stubs_ota_pico_relay/) whose /I precedes @hostTestsRsp's own /I
// list -- see build_host_tests.ps1's registration block for this exe and
// that directory's freertos/task.h for why a private, controllable fake
// clock is required (the shared stub's xTaskGetTickCount() is hardcoded to
// 0, which would make relay_wait_for_states()'s timeout branch literally
// unreachable and hang this executable on any unmatched wait).
//
// Driving the state machine: ota_pico_relay_start() is called for real (to
// exercise its own guard/populate logic), then relay_task_fn(NULL) is
// invoked directly -- the private xTaskCreate() stub never runs the task
// function itself, same convention as every other host test that
// #includes a FreeRTOS-task-shaped .c file.
//
// Scope note: pico_update_attempts_next_slot() (persist/pico_update_attempts.c)
// is a SEPARATE module ota_pico_relay.c never calls or references -- it is
// invoked only from pico_auto_update_boot.c, and already has its own host
// test (test_pico_update_attempts.c). "Retry/slot-alternation" coverage
// here is therefore scoped to what ota_pico_relay.c actually owns: its own
// RELAY_MAX_RETRANSMIT_ROUNDS gap-retry loop.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// --- Fakes for everything ota_pico_relay.c depends on outside itself ------

// esp_partition_t / esp_partition_find_first / esp_partition_read
#include "esp_partition.h"

#define FAKE_PART_SIZE (900u * 1024u)
static uint8_t g_fake_flash[FAKE_PART_SIZE];
static esp_partition_t g_fake_partition = {
    .address = 0,
    .size = FAKE_PART_SIZE,
    .label = "pico_img",
    .type = ESP_PARTITION_TYPE_DATA,
    .subtype = ESP_PARTITION_SUBTYPE_DATA_UNDEFINED,
    .encrypted = false,
};
static bool g_fake_partition_present = true;
static bool g_fake_partition_read_fail = false;

const esp_partition_t *esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype,
                                                 const char *label)
{
    (void)type;
    (void)subtype;
    if (!g_fake_partition_present) {
        return NULL;
    }
    if (label && strcmp(label, "pico_img") == 0) {
        return &g_fake_partition;
    }
    return NULL;
}

esp_err_t esp_partition_read(const esp_partition_t *partition, size_t src_offset, void *dst, size_t size)
{
    (void)partition;
    if (g_fake_partition_read_fail) {
        return ESP_FAIL;
    }
    if (src_offset + size > sizeof(g_fake_flash)) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(dst, g_fake_flash + src_offset, size);
    return ESP_OK;
}

// pico_image_source.c (linked for pico_image_source_staged_caps(), the S7_PERSIST scan) calls this from
// pico_image_source_describe(); the relay never calls describe.
bool pico_image_manifest_load(uint32_t *length, uint32_t *crc)
{
    (void)length;
    (void)crc;
    return false;
}

// Never called by this module, but esp_partition.h declares them --
// definitions needed to link.
esp_err_t esp_partition_write(const esp_partition_t *partition, size_t dst_offset, const void *src, size_t size)
{
    (void)partition;
    (void)dst_offset;
    (void)src;
    (void)size;
    return ESP_OK;
}
esp_err_t esp_partition_erase_range(const esp_partition_t *partition, size_t offset, size_t size)
{
    (void)partition;
    (void)offset;
    (void)size;
    return ESP_OK;
}
uint32_t esp_partition_get_main_flash_sector_size(void) { return 4096u; }
esp_partition_iterator_t esp_partition_find(esp_partition_type_t type, esp_partition_subtype_t subtype,
                                             const char *label)
{
    (void)type;
    (void)subtype;
    (void)label;
    return NULL;
}
const esp_partition_t *esp_partition_get(esp_partition_iterator_t iterator)
{
    (void)iterator;
    return NULL;
}
esp_partition_iterator_t esp_partition_next(esp_partition_iterator_t iterator)
{
    (void)iterator;
    return NULL;
}
esp_err_t esp_partition_iterator_release(esp_partition_iterator_t iterator)
{
    (void)iterator;
    return ESP_OK;
}

// --- SafetyLinkClass / safety_link_* fakes ---------------------------------
#include "safety_link.h"

static SafetyLinkClass g_fake_link; // zero-initialized, never dereferenced -- every
                                     // safety_link_* call below is faked.

// safety_link_set_update_in_progress() call counter/last value.
static int g_set_update_in_progress_calls = 0;
static bool g_set_update_in_progress_last = false;

esp_err_t safety_link_set_update_in_progress(SafetyLinkClass *link, bool in_progress)
{
    (void)link;
    g_set_update_in_progress_calls++;
    g_set_update_in_progress_last = in_progress;
    return ESP_OK;
}

// --- Post-COMPLETE reboot fakes (relay_reboot_into_new_slot) ----------------
#include "relay_authority.h"

static bool g_fake_profile_running = false;
static bool g_fake_autotune_running = false;
void relay_authority_heat_run_active(bool *profile, bool *autotune)
{
    if (profile) {
        *profile = g_fake_profile_running;
    }
    if (autotune) {
        *autotune = g_fake_autotune_running;
    }
}

static int g_fake_arm_calls = 0;
static int g_fake_disarm_calls = 0;
static bool g_fake_armed = false;
static uint32_t g_fake_ticks_at_disarm = 0;
static bool g_fake_armed_during_reboot = false;
void safety_link_arm_update_trip_clear(SafetyLinkClass *link)
{
    (void)link;
    g_fake_arm_calls++;
    g_fake_armed = true;
}
void safety_link_disarm_update_trip_clear(void)
{
    g_fake_disarm_calls++;
    g_fake_ticks_at_disarm = g_ota_pico_relay_fake_ticks;
    g_fake_armed = false;
}
bool safety_link_update_trip_clear_armed(void) { return g_fake_armed; }

static int g_fake_reboot_calls = 0;
static esp_err_t g_fake_reboot_err = ESP_OK;
static safety_link_reboot_outcome_t g_fake_reboot_outcome = SAFETY_LINK_REBOOT_OUTCOME_ACCEPTED;
static bool g_fake_rebooted = false;
static uint8_t g_fake_reboot_refusal = 0;
// NO_REPLY outcome where the Pico nevertheless really rebooted (reply lost).
static bool g_fake_noreply_really_rebooted = false;
// First N post-reboot status reads report an S6a trip (0x0020), then the clean status_after.
static int g_fake_s6a_polls = 0;
static uint32_t g_fake_ticks_at_reboot = 0;
// Status before the reboot request, and what the link reports once the Pico "came back".
static safety_link_status_t g_fake_status_before;
static safety_link_status_t g_fake_status_after;
static bool g_fake_comes_back = true;
// Polls (after the reboot) that report the new boot's reboot_seq but NOT yet its slot (a DIAG landed before the
// new boot's Frame A): the cached slot byte is unknown. The stale cached "before" slot must never be compared.
static int g_fake_after_unknown_slot_polls = 0;
// After the reboot the link reports this trip (set via g_fake_status_after.diag_*), used by the S6a-latched test.
static int g_fake_register_calls = 0;
bool stack_margin_register(const char *name, void *task_handle_slot, uint32_t configured_stack_bytes)
{
    (void)name; (void)task_handle_slot; (void)configured_stack_bytes;
    g_fake_register_calls++;
    return true;
}
// Progress sampler: the relay's reported percent must never go down within one run.
static int g_progress_regressions = 0;
static int g_progress_last = 0;
static void progress_sample(void);

esp_err_t safety_link_send_reboot(SafetyLinkClass *link, safety_link_reboot_outcome_t *outcome, uint8_t *refusal,
                                  uint8_t *a, uint8_t *b)
{
    (void)link;
    (void)a;
    (void)b;
    g_fake_reboot_calls++;
    g_fake_armed_during_reboot = g_fake_armed;
    g_fake_ticks_at_reboot = g_ota_pico_relay_fake_ticks;
    if (outcome) {
        *outcome = g_fake_reboot_outcome;
    }
    if (refusal) {
        *refusal = g_fake_reboot_refusal;
    }
    if (g_fake_reboot_err == ESP_OK && (g_fake_reboot_outcome == SAFETY_LINK_REBOOT_OUTCOME_ACCEPTED ||
                                        g_fake_reboot_outcome == SAFETY_LINK_REBOOT_OUTCOME_CONFIRMED_BY_BOOT_ID)) {
        g_fake_rebooted = true;
    }
    if (g_fake_reboot_err == ESP_OK && g_fake_reboot_outcome == SAFETY_LINK_REBOOT_OUTCOME_NO_REPLY &&
        g_fake_noreply_really_rebooted) {
        g_fake_rebooted = true;
    }
    return g_fake_reboot_err;
}

esp_err_t safety_link_get_status(SafetyLinkClass *link, safety_link_status_t *out)
{
    (void)link;
    progress_sample();
    if (g_fake_rebooted && g_fake_comes_back && g_fake_after_unknown_slot_polls > 0) {
        g_fake_after_unknown_slot_polls--;
        *out = g_fake_status_after;
        out->pico_active_slot_known = false;
        out->pico_active_slot_is_b = g_fake_status_before.pico_active_slot_is_b; // stale value if wrongly used
    } else if (g_fake_rebooted && g_fake_comes_back && g_fake_s6a_polls > 0) {
        g_fake_s6a_polls--;
        *out = g_fake_status_after;
        out->diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
        out->diag_trip_reason = 6;
        out->diag_trip_mask = 0x0020;
    } else if (g_fake_rebooted) {
        *out = g_fake_comes_back ? g_fake_status_after : g_fake_status_before;
    } else {
        *out = g_fake_status_before;
    }
    return ESP_OK;
}

static void fake_reboot_reset(void)
{
    g_fake_profile_running = false;
    g_fake_autotune_running = false;
    g_fake_arm_calls = 0;
    g_fake_disarm_calls = 0;
    g_fake_armed = false;
    g_fake_armed_during_reboot = false;
    g_fake_reboot_calls = 0;
    g_fake_reboot_err = ESP_OK;
    g_fake_reboot_outcome = SAFETY_LINK_REBOOT_OUTCOME_ACCEPTED;
    g_fake_reboot_refusal = 0;
    g_fake_rebooted = false;
    g_fake_noreply_really_rebooted = false;
    g_fake_s6a_polls = 0;
    g_fake_comes_back = true;
    g_fake_after_unknown_slot_polls = 0;
    memset(&g_fake_status_before, 0, sizeof(g_fake_status_before));
    g_fake_status_before.link_up = true;
    g_fake_status_before.diag_since_reboot = true;
    g_fake_status_before.pico_reboot_seq = 5;
    g_fake_status_before.pico_active_slot_known = true;
    g_fake_status_before.pico_active_slot_is_b = true;
    g_fake_status_after = g_fake_status_before;
    g_fake_status_after.pico_reboot_seq = 6;
    g_fake_status_after.pico_active_slot_is_b = false; // flipped by the update
    g_fake_status_after.diag_state = SAFETY_LINK_DIAG_STATE_ARMED;
}

// Every frame ever sent, recorded so tests can assert on command bytes
// (e.g. UPDATE_ABORT was sent on a failure path, or a specific gap chunk
// offset was resent).
#define FAKE_SENT_FRAMES_MAX 256
typedef struct {
    uint8_t cmd;
    uint32_t len;
    uint8_t payload[1 + 4 + 248];
} fake_sent_frame_t;
static fake_sent_frame_t g_sent_frames[FAKE_SENT_FRAMES_MAX];
static int g_sent_frames_count = 0;

esp_err_t safety_link_send_update_frame(SafetyLinkClass *link, const uint8_t *payload, size_t length)
{
    (void)link;
    if (g_sent_frames_count < FAKE_SENT_FRAMES_MAX && length > 0 && length <= sizeof(g_sent_frames[0].payload)) {
        g_sent_frames[g_sent_frames_count].cmd = payload[0];
        g_sent_frames[g_sent_frames_count].len = (uint32_t)length;
        memcpy(g_sent_frames[g_sent_frames_count].payload, payload, length);
        g_sent_frames_count++;
    }
    return ESP_OK;
}

static int fake_sent_frames_count_cmd(uint8_t cmd)
{
    int n = 0;
    for (int i = 0; i < g_sent_frames_count; i++) {
        if (g_sent_frames[i].cmd == cmd) {
            n++;
        }
    }
    return n;
}

// FIFO queue of scripted safety_link_get_update_status() replies. Each
// entry's age_ms is always reported as 0 (so the freshness check in
// relay_wait_for_states() -- age_ms <= elapsed -- always passes immediately,
// since elapsed >= 0). Once exhausted, every subsequent call advances the
// fake clock by a large fixed amount and returns a non-ESP_OK error --
// guaranteeing any relay_wait_for_states() call relying on an exhausted
// queue times out for real on its very next loop iteration, regardless of
// its specific deadline.
#define FAKE_STATUS_QUEUE_MAX 32
static safety_link_update_status_t g_status_queue[FAKE_STATUS_QUEUE_MAX];
// Parallel "stale" marker per queued entry -- see fake_status_push_stale()'s
// own comment for why this exists (opus review 2026-09-23: distinguishing a
// genuinely-timed-out round from one that merely consumed the next real
// entry early).
static uint8_t g_status_stale[FAKE_STATUS_QUEUE_MAX];
static int g_status_queue_len = 0;
static int g_status_queue_pos = 0;

static void fake_status_reset(void)
{
    memset(g_status_queue, 0, sizeof(g_status_queue));
    memset(g_status_stale, 0, sizeof(g_status_stale));
    g_status_queue_len = 0;
    g_status_queue_pos = 0;
}

static void fake_status_push(uint8_t state, uint8_t last_error, uint8_t gap_count, const uint16_t *gaps)
{
    if (g_status_queue_len >= FAKE_STATUS_QUEUE_MAX) {
        return;
    }
    safety_link_update_status_t *st = &g_status_queue[g_status_queue_len];
    g_status_stale[g_status_queue_len] = 0;
    g_status_queue_len++;
    memset(st, 0, sizeof(*st));
    st->state = state;
    st->last_error = last_error;
    st->gap_count = gap_count;
    for (uint8_t i = 0; i < gap_count && i < SAFETY_LINK_UPDATE_STATUS_MAX_GAPS; i++) {
        st->gap_chunk_indices[i] = gaps[i];
    }
}

// Pushes a queue slot that IS consumed (advances g_status_queue_pos, so a
// later push still lands after it in FIFO order) but is reported with an
// enormous out_age_ms, so relay_wait_for_states()'s own freshness check
// (age_ms <= elapsed) rejects it every time -- modelling a real "nothing
// fresh this round" condition rather than relying on queue underrun, which
// (per the opus review this responds to) can be silently satisfied by the
// NEXT round's real entry instead of ever exercising the timeout path.
static void fake_status_push_stale(void)
{
    fake_status_push(0, 0, 0, NULL);
    g_status_stale[g_status_queue_len - 1] = 1;
}

uint32_t g_ota_pico_relay_fake_ticks = 0; // definition; declared extern by stubs_ota_pico_relay/freertos/task.h

esp_err_t safety_link_get_update_status(SafetyLinkClass *link, safety_link_update_status_t *out, uint32_t *out_age_ms)
{
    (void)link;
    if (g_status_queue_pos < g_status_queue_len) {
        int idx = g_status_queue_pos++;
        *out = g_status_queue[idx];
        if (out_age_ms) {
            // 0xFFFFFFFFu is never <= any realistic `elapsed` value computed
            // from the fake tick counter, so this entry never passes
            // relay_wait_for_states()'s freshness check -- it is consumed
            // (advances the queue) but never accepted.
            *out_age_ms = g_status_stale[idx] ? 0xFFFFFFFFu : 0u;
        }
        return ESP_OK;
    }
    // Exhausted -- force any waiter relying on this to time out for real.
    g_ota_pico_relay_fake_ticks += 100000000u;
    return ESP_ERR_NOT_FOUND;
}

// --- ota_state.h / ota_record.h fakes --------------------------------------
#include "ota_state.h"
#include "ota_record.h"

static int g_ota_http_update_end_calls = 0;
void ota_http_update_end(void) { g_ota_http_update_end_calls++; }

static int g_ota_record_append_calls = 0;
static ota_record_t g_last_ota_record;

void ota_record_fill(ota_record_t *out, uint32_t uptime_s, const char *processor, const char *version_before,
                      const char *version_after, bool success, const char *reason,
                      const char *image_sha256_hex_or_null)
{
    memset(out, 0, sizeof(*out));
    out->version = OTA_RECORD_VERSION;
    out->uptime_s = uptime_s;
    strncpy(out->processor, processor ? processor : "", sizeof(out->processor) - 1);
    strncpy(out->version_before, version_before ? version_before : "", sizeof(out->version_before) - 1);
    strncpy(out->version_after, version_after ? version_after : "", sizeof(out->version_after) - 1);
    out->success = success ? 1 : 0;
    strncpy(out->reason, reason ? reason : "", sizeof(out->reason) - 1);
    strncpy(out->image_sha256_hex, image_sha256_hex_or_null ? image_sha256_hex_or_null : "",
            sizeof(out->image_sha256_hex) - 1);
}

esp_err_t ota_record_append(const ota_record_t *rec)
{
    g_ota_record_append_calls++;
    g_last_ota_record = *rec;
    return ESP_OK;
}

esp_err_t ota_record_load(ota_record_t *out)
{
    (void)out;
    return ESP_ERR_NVS_NOT_FOUND;
}

// hal_time_now_us() -- real definition linked from hwAbstraction/host/fake_time.c
#include "hal_time.h"

// --- The module under test -------------------------------------------------
#include "../drivers/net/ota_pico_relay.c"

static void progress_sample(void)
{
    ota_pico_relay_status_t ps;
    ota_pico_relay_get_status(&ps);
    if ((int)ps.percent < g_progress_last) {
        g_progress_regressions++;
    }
    g_progress_last = (int)ps.percent;
}

// --- Test scaffolding --------------------------------------------------

static int g_failures = 0;
static int g_tests = 0;

#define CHECK(cond)                                                                                                  \
    do {                                                                                                             \
        g_tests++;                                                                                                   \
        if (!(cond)) {                                                                                               \
            g_failures++;                                                                                            \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                   \
        }                                                                                                            \
    } while (0)

// Resets every static this module owns, plus every fake's state, between
// test cases -- same "local helper in the test file itself" convention
// test_zones_http.c's reconcile_test_reset() uses (no production-code hook
// needed: this file already has direct access to every static after
// #include-ing the real .c file).
static void test_reset_relay_state(void)
{
    s_pico_img_partition = NULL; // re-lookup every test (partition presence may change between cases)
    s_phase = OTA_PICO_RELAY_PHASE_IDLE;
    s_percent = 0;
    memset(s_last_error, 0, sizeof(s_last_error));
    s_relay_running = false;
    s_relay_task = NULL;
    memset(&s_relay_args, 0, sizeof(s_relay_args));

    g_ota_pico_relay_fake_ticks = 0;
    g_set_update_in_progress_calls = 0;
    g_set_update_in_progress_last = false;
    g_sent_frames_count = 0;
    g_ota_http_update_end_calls = 0;
    g_ota_record_append_calls = 0;
    memset(&g_last_ota_record, 0, sizeof(g_last_ota_record));
    fake_status_reset();
    fake_reboot_reset();

    g_fake_partition_present = true;
    g_fake_partition_read_fail = false;
    memset(g_fake_flash, 0xAA, sizeof(g_fake_flash));
}

// Runs one full relay attempt (start + task body) for a small image, after
// the caller has pre-loaded g_status_queue via fake_status_push(). Returns
// the final status via ota_pico_relay_get_status().
static void run_relay(uint32_t image_length)
{
    bool started = ota_pico_relay_start(&g_fake_link, image_length, 0x12345678u, NULL, NULL);
    CHECK(started);
    relay_task_fn(NULL); // xTaskCreate() stub never invokes this itself
}

// --- Happy path: BEGIN -> ERASING -> RECEIVING -> SENDING -> RETRANSMIT
// (0 gaps) -> FINISHING -> COMPLETE -> DONE ---------------------------------
static void test_happy_path_with_erase(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_ERASING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL); // first retransmit-round poll: 0 gaps
    fake_status_push(SAFETY_LINK_UPDATE_STATE_COMPLETE, 0, 0, NULL);  // UPDATE_END reply

    run_relay(1000);

    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_DONE);
    CHECK(st.percent == 100);
    CHECK(strncmp(st.last_error, "ok", 2) == 0);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_BEGIN) == 1);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_DATA) >= 1);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_END) == 1);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_ABORT) == 0);
    CHECK(g_ota_http_update_end_calls == 1);
    CHECK(g_ota_record_append_calls == 1);
    CHECK(g_last_ota_record.success == 1);
    CHECK(g_set_update_in_progress_calls == 2); // true then false
    CHECK(g_set_update_in_progress_last == false);
    CHECK(s_relay_running == false);
}

// --- Post-COMPLETE reboot into the new slot ----------------------------------
static void run_happy_relay(void)
{
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_COMPLETE, 0, 0, NULL);
    run_relay(500);
}

static void test_reboot_after_complete_ready(void)
{
    test_reset_relay_state();
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_DONE);
    CHECK(g_fake_reboot_calls == 1);
    CHECK(g_fake_arm_calls == 1 && g_fake_disarm_calls == 1);
    CHECK(g_fake_armed_during_reboot); // the trip-clear window is open BEFORE the reboot is sent
    CHECK(!g_fake_armed);              // and closed again on return
    CHECK(strstr(st.last_error, "rebooted into the new slot and is ready") != NULL);
    // finding 5: the window stays open for an untripped run of >= 1 s after the Pico is first seen back
    CHECK((uint32_t)(g_fake_ticks_at_disarm - g_fake_ticks_at_reboot) >= 1250u);
    CHECK(g_ota_http_update_end_calls == 1);
}

static void test_reboot_skipped_while_firing(void)
{
    test_reset_relay_state();
    g_fake_profile_running = true;
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED); // finding 3: never "ok" when the Pico was not rebooted
    CHECK(g_fake_reboot_calls == 0);
    CHECK(g_fake_arm_calls == 0);
    CHECK(strstr(st.last_error, "NOT rebooted") != NULL);

    test_reset_relay_state();
    g_fake_autotune_running = true;
    run_happy_relay();
    CHECK(g_fake_reboot_calls == 0);
    CHECK(g_fake_arm_calls == 0);
}

static void test_reboot_refused_not_failure_and_disarms(void)
{
    // A real refusal (ARMED) stays a failure, not a deferral, and closes the trip-clear window.
    test_reset_relay_state();
    g_fake_reboot_outcome = SAFETY_LINK_REBOOT_OUTCOME_REFUSED;
    g_fake_reboot_refusal = KILNLINK_REBOOT_RESULT_REASON_ARMED;
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(!st.deferred);
    CHECK(strstr(st.last_error, "NOT rebooted") != NULL);
    CHECK(g_fake_arm_calls == 1 && g_fake_disarm_calls == 1);
    CHECK(!g_fake_armed);

    // The Pico's own S7 gate (ESTOP_RELEASED, a race with the live level) is a deferral.
    test_reset_relay_state();
    g_fake_reboot_outcome = SAFETY_LINK_REBOOT_OUTCOME_REFUSED;
    g_fake_reboot_refusal = KILNLINK_REBOOT_RESULT_REASON_ESTOP_RELEASED;
    run_happy_relay();
    ota_pico_relay_get_status(&st);
    CHECK(st.deferred);
    CHECK(strstr(st.last_error, "E-stop") != NULL);
    CHECK(!g_fake_armed);

    // UNKNOWN while S7 is latched (older Pico) is a deferral too; UNKNOWN without S7 is not.
    test_reset_relay_state();
    g_fake_status_before.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_before.diag_trip_reason = 8;
    g_fake_status_before.diag_trip_mask = 0x0080;
    g_fake_status_before.flags = SAFETY_FLAG_ESTOP; // pressed per telemetry, so the REBOOT is sent
    g_fake_reboot_outcome = SAFETY_LINK_REBOOT_OUTCOME_REFUSED;
    g_fake_reboot_refusal = KILNLINK_REBOOT_RESULT_REASON_UNKNOWN;
    run_happy_relay();
    ota_pico_relay_get_status(&st);
    CHECK(g_fake_reboot_calls == 1);
    CHECK(st.deferred);

    test_reset_relay_state();
    g_fake_reboot_outcome = SAFETY_LINK_REBOOT_OUTCOME_REFUSED;
    g_fake_reboot_refusal = KILNLINK_REBOOT_RESULT_REASON_UNKNOWN;
    run_happy_relay();
    ota_pico_relay_get_status(&st);
    CHECK(!st.deferred);
}

// MED-A: S7 latched + E-stop released => deferred up front, no REBOOT sent, instruction leads the text;
// E-stop pressed => the REBOOT is sent. A repeated deferral does not rewrite the last update record.
static void test_s7_released_defers_reboot(void)
{
    test_reset_relay_state();
    g_fake_status_before.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_before.diag_trip_reason = 8;
    g_fake_status_before.diag_trip_mask = 0x0080;
    g_fake_status_before.flags = 0; // E-stop released
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(g_fake_reboot_calls == 0);
    CHECK(g_fake_arm_calls == 0);
    CHECK(st.deferred);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "E-stop") != NULL);
    CHECK(strstr(st.last_error, "E-stop") - st.last_error < 50 - 6); // instruction inside the 50-char readiness cut
    CHECK(g_ota_record_append_calls == 1);                           // BEGIN was accepted: a real state change

    // Second pass (image already staged, BEGIN not accepted): still deferred, record NOT rewritten.
    int appended = g_ota_record_append_calls;
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED_RUNNING_IMAGE_OVERLAP, 0, 0, NULL); // already staged
    run_relay(500);
    ota_pico_relay_get_status(&st);
    CHECK(st.deferred);
    CHECK(g_fake_reboot_calls == 0);
    CHECK(g_ota_record_append_calls == appended);

    // E-stop pressed: the REBOOT is sent.
    test_reset_relay_state();
    g_fake_status_before.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_before.diag_trip_reason = 8;
    g_fake_status_before.diag_trip_mask = 0x0080;
    g_fake_status_before.flags = SAFETY_FLAG_ESTOP;
    run_happy_relay();
    CHECK(g_fake_reboot_calls == 1);
}

// S7 capability: the staged image's identity record (v3) carries S7_PERSIST => the pre-send deferral is skipped
// and the REBOOT goes out with S7 latched and the E-stop released; a v2-only record or a v3 record without the
// bit keeps the deferral; a Pico that still refuses ESTOP_RELEASED (old firmware gate) stays a deferral.
static void put_identity(size_t off, bool v3, uint32_t caps)
{
    if (v3) {
        saftyfw_image_identity_v3_t r;
        memset(&r, 0, sizeof(r));
        r.magic0 = SAFTYFW_IMAGE_IDENTITY_MAGIC0;
        r.magic1 = SAFTYFW_IMAGE_IDENTITY_MAGIC1;
        r.record_version = SAFTYFW_IMAGE_IDENTITY_RECORD_VERSION_V3;
        r.commit_len = 7;
        memcpy(r.commit, "abc1234", 7);
        r.capability_flags = caps;
        r.magic_end = SAFTYFW_IMAGE_IDENTITY_MAGIC_END;
        memcpy(g_fake_flash + off, &r, sizeof(r));
    } else {
        saftyfw_image_identity_t r;
        memset(&r, 0, sizeof(r));
        r.magic0 = SAFTYFW_IMAGE_IDENTITY_MAGIC0;
        r.magic1 = SAFTYFW_IMAGE_IDENTITY_MAGIC1;
        r.record_version = SAFTYFW_IMAGE_IDENTITY_RECORD_VERSION;
        r.commit_len = 7;
        memcpy(r.commit, "abc1234", 7);
        r.magic_end = SAFTYFW_IMAGE_IDENTITY_MAGIC_END;
        memcpy(g_fake_flash + off, &r, sizeof(r));
    }
}

static void s7_released_status(void)
{
    g_fake_status_before.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_before.diag_trip_reason = 8;
    g_fake_status_before.diag_trip_mask = 0x0080;
    g_fake_status_before.flags = 0; // E-stop released
    g_fake_status_after.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_after.diag_trip_reason = 8;
    g_fake_status_after.diag_trip_mask = 0x0080; // the new image restored the latch
}

static void test_s7_persist_image_sends_reboot_with_estop_released(void)
{
    ota_pico_relay_status_t st;

    test_reset_relay_state(); // v2 + v3 records with S7_PERSIST, E-stop released, S7 latched
    put_identity(100, false, 0u);
    put_identity(200, true, SAFTYFW_IMAGE_CAP_S7_PERSIST);
    s7_released_status();
    run_happy_relay();
    ota_pico_relay_get_status(&st);
    CHECK(g_fake_reboot_calls == 1);
    CHECK(!st.deferred);

    test_reset_relay_state(); // v3 record straddling a 1 KB scan-chunk boundary is still found
    put_identity(100, false, 0u);
    put_identity(1024 - 32, true, SAFTYFW_IMAGE_CAP_S7_PERSIST);
    s7_released_status();
    ota_pico_relay_status_t st2;
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_COMPLETE, 0, 0, NULL);
    run_relay(3000);
    ota_pico_relay_get_status(&st2);
    CHECK(g_fake_reboot_calls == 1);

    test_reset_relay_state(); // v2-only record: deferral as before
    put_identity(200, false, 0u);
    s7_released_status();
    run_happy_relay();
    ota_pico_relay_get_status(&st);
    CHECK(g_fake_reboot_calls == 0);
    CHECK(st.deferred);

    test_reset_relay_state(); // v3 without the bit: deferral
    put_identity(100, false, 0u);
    put_identity(200, true, 0u);
    s7_released_status();
    run_happy_relay();
    ota_pico_relay_get_status(&st);
    CHECK(g_fake_reboot_calls == 0);
    CHECK(st.deferred);

    test_reset_relay_state(); // an unrelated capability bit alone is not S7_PERSIST: deferral
    put_identity(100, false, 0u);
    put_identity(200, true, 0x2u);
    s7_released_status();
    run_happy_relay();
    ota_pico_relay_get_status(&st);
    CHECK(g_fake_reboot_calls == 0);
    CHECK(st.deferred);

    test_reset_relay_state(); // review L1: a v3 record whose commit differs from the v2 record grants nothing
    put_identity(100, false, 0u);
    put_identity(200, true, SAFTYFW_IMAGE_CAP_S7_PERSIST);
    g_fake_flash[200 + offsetof(saftyfw_image_identity_v3_t, commit)] = 'x';
    s7_released_status();
    run_happy_relay();
    ota_pico_relay_get_status(&st);
    CHECK(g_fake_reboot_calls == 0);
    CHECK(st.deferred);

    test_reset_relay_state(); // review L1: a v3 record with no v2 record in the image grants nothing
    put_identity(200, true, SAFTYFW_IMAGE_CAP_S7_PERSIST);
    s7_released_status();
    run_happy_relay();
    ota_pico_relay_get_status(&st);
    CHECK(g_fake_reboot_calls == 0);
    CHECK(st.deferred);

    test_reset_relay_state(); // old Pico firmware still refuses ESTOP_RELEASED: stays a deferral
    put_identity(100, false, 0u);
    put_identity(200, true, SAFTYFW_IMAGE_CAP_S7_PERSIST);
    s7_released_status();
    g_fake_reboot_outcome = SAFETY_LINK_REBOOT_OUTCOME_REFUSED;
    g_fake_reboot_refusal = KILNLINK_REBOOT_RESULT_REASON_ESTOP_RELEASED;
    run_happy_relay();
    ota_pico_relay_get_status(&st);
    CHECK(g_fake_reboot_calls == 1);
    CHECK(st.deferred);
    CHECK(strstr(st.last_error, "E-stop") != NULL);
    CHECK(!g_fake_armed);
}

// LOW-D: the attempt is recorded synchronously on the relay task when BEGIN is accepted, before any UPDATE_DATA;
// a failed record stops the run; a deferral (BEGIN not accepted) never calls the hook.
static int g_hook_calls = 0;
static int g_hook_data_frames_seen = -1;
static bool g_hook_result = true;
static bool test_begin_hook(void)
{
    g_hook_calls++;
    g_hook_data_frames_seen = fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_DATA);
    return g_hook_result;
}

static void test_begin_hook_runs_before_data_and_failure_stops_run(void)
{
    test_reset_relay_state();
    g_hook_calls = 0;
    g_hook_result = true;
    ota_pico_relay_set_begin_hook(test_begin_hook);
    run_happy_relay();
    CHECK(g_hook_calls == 1);
    CHECK(g_hook_data_frames_seen == 0); // recorded before the first UPDATE_DATA
    CHECK(s_begin_hook == NULL);         // one-shot: cleared when the run ends

    // Record write fails: no data is streamed, ABORT is sent, the run fails.
    test_reset_relay_state();
    g_hook_calls = 0;
    g_hook_result = false;
    ota_pico_relay_set_begin_hook(test_begin_hook);
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(g_hook_calls == 1);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "could not be recorded") != NULL);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_DATA) == 0);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_ABORT) == 1);
    CHECK(g_fake_reboot_calls == 0);

    // A deferral (running slot unconfirmed) never reaches the hook.
    test_reset_relay_state();
    g_hook_calls = 0;
    g_hook_result = true;
    ota_pico_relay_set_begin_hook(test_begin_hook);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED_CONFIRM_PENDING, 0, 0, NULL);
    run_relay(500);
    ota_pico_relay_get_status(&st);
    CHECK(st.deferred);
    CHECK(g_hook_calls == 0);
}

static void test_reboot_never_comes_back_fails(void)
{
    test_reset_relay_state();
    g_fake_comes_back = false;
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "did not report back") != NULL);
    CHECK(!g_fake_armed);
    CHECK(g_ota_http_update_end_calls == 1);
}

static void test_reboot_back_on_old_slot_fails(void)
{
    test_reset_relay_state();
    g_fake_status_after.pico_active_slot_is_b = g_fake_status_before.pico_active_slot_is_b;
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "still on its previous slot") != NULL);
    CHECK(!g_fake_armed);
}

static void test_reboot_seq_before_slot_not_false_failure(void)
{
    test_reset_relay_state();
    g_fake_after_unknown_slot_polls = 3; // reboot_seq changed, slot not yet reported for the new boot
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_DONE);
    CHECK(strstr(st.last_error, "still on its previous slot") == NULL);
    CHECK(strstr(st.last_error, "and is ready") != NULL);
}

static void test_reboot_s6a_still_latched_not_ok(void)
{
    test_reset_relay_state();
    g_fake_status_after.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_after.diag_trip_reason = 6;
    g_fake_status_after.diag_trip_mask = 0x0020;
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "NOT ready") != NULL);
    CHECK(!g_fake_armed);
}

static void test_progress_is_monotonic_and_task_registered(void)
{
    test_reset_relay_state();
    g_fake_register_calls = 0;
    g_progress_regressions = 0;
    g_progress_last = 0;
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.percent == 100);
    CHECK(g_progress_regressions == 0);
    CHECK(g_fake_register_calls == 1);
}

static void test_reboot_reports_still_latched_trip(void)
{
    test_reset_relay_state();
    g_fake_status_after.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_after.diag_trip_reason = 1;
    g_fake_status_after.diag_trip_mask = 0x0001;
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED); // finding 6: a real trip is never "ok"
    CHECK(strstr(st.last_error, "latched") != NULL);
    CHECK(!g_fake_armed);
}

// Finding 2: a latched real trip before the reboot refuses it (a Pico reboot would erase the latch).
static void test_reboot_refused_over_latched_trip(void)
{
    test_reset_relay_state();
    g_fake_status_before.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_before.diag_trip_reason = 1;
    g_fake_status_before.diag_trip_mask = 0x0001;
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(g_fake_reboot_calls == 0);
    CHECK(g_fake_arm_calls == 0);
    CHECK(strstr(st.last_error, "0x0001") != NULL);

    // S6a plus another guard is still a real trip.
    test_reset_relay_state();
    g_fake_status_before.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_before.diag_trip_reason = 6;
    g_fake_status_before.diag_trip_mask = 0x0021;
    run_happy_relay();
    CHECK(g_fake_reboot_calls == 0);

    // Exactly S6a (the update's own leftover) does not block the reboot.
    test_reset_relay_state();
    g_fake_status_before.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_before.diag_trip_reason = 6;
    g_fake_status_before.diag_trip_mask = 0x0020;
    run_happy_relay();
    CHECK(g_fake_reboot_calls == 1);
}

// Owner 2026-11-29: an update must complete with the E-stop pressed (S7, mask 0x0080, latched).
static void test_estop_pressed_update_succeeds(void)
{
    test_reset_relay_state();
    g_fake_status_before.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_before.diag_trip_reason = 8;
    g_fake_status_before.diag_trip_mask = 0x0080;
    g_fake_status_before.flags = SAFETY_FLAG_ESTOP; // pressed
    g_fake_status_after.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_after.diag_trip_reason = 8;
    g_fake_status_after.diag_trip_mask = 0x0080;
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(g_fake_reboot_calls == 1);                 // S7 before does not refuse the reboot
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_DONE);    // S7-only after the flip is success
    CHECK(strstr(st.last_error, "S7 E-stop latch still set") != NULL);
    CHECK(strstr(st.last_error, "clear it)") != NULL);              // full instruction present
    CHECK(strlen(st.last_error) <= 79);                              // "Pico update ok: %.79s" fits the 96-byte decision
    CHECK(!g_fake_armed);

    // S7 combined with another real trip bit before the reboot is still refused.
    test_reset_relay_state();
    g_fake_status_before.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_before.diag_trip_reason = 8;
    g_fake_status_before.diag_trip_mask = 0x0081;
    run_happy_relay();
    CHECK(g_fake_reboot_calls == 0);

    // After the reboot a trip that is not exactly S7 (here S7|S1) is a failure, never success.
    test_reset_relay_state();
    g_fake_status_after.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_after.diag_trip_reason = 1;
    g_fake_status_after.diag_trip_mask = 0x0081;
    run_happy_relay();
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "NOT ready") != NULL);
}

static void test_trip_mask_allows_begin(void)
{
    CHECK(ota_pico_relay_trip_mask_allows_begin(0x0000));
    CHECK(ota_pico_relay_trip_mask_allows_begin(0x0080));
    CHECK(ota_pico_relay_trip_mask_allows_begin(0x00A0)); /* defensive only: the Pico never sends a multi-bit mask */
    CHECK(!ota_pico_relay_trip_mask_allows_begin(0x0020)); // Pico BEGIN refuses S6a alone: stand down, no budget
    CHECK(!ota_pico_relay_trip_mask_allows_begin(0x0001));
    CHECK(!ota_pico_relay_trip_mask_allows_begin(0x0081));
    CHECK(!ota_pico_relay_trip_mask_allows_begin(0x0880));
}

// Finding 3: NO_REPLY keeps the window armed and watches reboot_seq; the Pico often rebooted anyway.
static void test_reboot_no_reply_but_rebooted_is_ready(void)
{
    test_reset_relay_state();
    g_fake_reboot_outcome = SAFETY_LINK_REBOOT_OUTCOME_NO_REPLY;
    g_fake_noreply_really_rebooted = true;
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_DONE);
    CHECK(g_fake_armed_during_reboot);
    CHECK(strstr(st.last_error, "and is ready") != NULL);
    CHECK(!g_fake_armed);
}

static void test_reboot_no_reply_not_rebooted_fails(void)
{
    test_reset_relay_state();
    g_fake_reboot_outcome = SAFETY_LINK_REBOOT_OUTCOME_NO_REPLY;
    g_fake_noreply_really_rebooted = false;
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "no reply") != NULL);
    CHECK((uint32_t)(g_ota_pico_relay_fake_ticks - g_fake_ticks_at_reboot) >= 60000u); // watched the whole return window
    CHECK(!g_fake_armed);
}

// Finding 5: the S6a that latches just after the Pico is first seen back is waited out, then a short
// untripped run is required before the window closes.
static void test_reboot_late_s6a_then_clean_is_ready(void)
{
    test_reset_relay_state();
    g_fake_s6a_polls = 6; // S6a visible for the first several samples after the reboot
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_DONE);
    CHECK(strstr(st.last_error, "and is ready") != NULL);
    CHECK(!g_fake_armed);
}

// Finding 6: a non-S6a trip stops the settle wait immediately instead of waiting out 35 s.
static void test_reboot_real_trip_does_not_wait_full_settle(void)
{
    test_reset_relay_state();
    g_fake_status_after.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_after.diag_trip_reason = 1;
    g_fake_status_after.diag_trip_mask = 0x0001;
    run_happy_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK((uint32_t)(g_ota_pico_relay_fake_ticks - g_fake_ticks_at_reboot) < 20000u);
    CHECK(!g_fake_armed);
}

// Happy path without an erase step (Pico already erased -- BEGIN reply is
// RECEIVING directly).
static void test_happy_path_no_erase(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL); // BEGIN reply
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL); // retransmit round: 0 gaps
    fake_status_push(SAFETY_LINK_UPDATE_STATE_COMPLETE, 0, 0, NULL);  // UPDATE_END reply

    run_relay(500);

    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_DONE);
    CHECK(g_ota_http_update_end_calls == 1);
}

// --- UPDATE_BEGIN failure transitions ---------------------------------

static void test_begin_timeout(void)
{
    test_reset_relay_state(); // empty queue -- every wait times out
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "no reply to UPDATE_BEGIN") != NULL);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_ABORT) == 1);
    CHECK(g_ota_http_update_end_calls == 1);
    CHECK(g_set_update_in_progress_last == false);
}

static void test_begin_refused_crc_mismatch(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED, SAFETY_LINK_UPDATE_ERR_CRC_MISMATCH, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "Pico refused UPDATE_BEGIN") != NULL);
    CHECK(strstr(st.last_error, "CRC mismatch") != NULL);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_ABORT) == 1);
    CHECK(g_ota_http_update_end_calls == 1);
}

static void test_begin_failed(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_FAILED, SAFETY_LINK_UPDATE_ERR_INTERNAL, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "FAILED") != NULL);
    CHECK(g_ota_http_update_end_calls == 1);
}

static void test_begin_aborted(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_ABORTED, 0, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "ABORTED") != NULL);
    CHECK(g_ota_http_update_end_calls == 1);
}

static void run_staged_relay(void)
{
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED_RUNNING_IMAGE_OVERLAP, 0, 0, NULL);
    run_relay(500);
}

static void test_begin_staged_reboot_covers_stale_slot_and_s6a(void)
{
    // Second relay_reboot_into_new_slot() call site (UPDATE_BEGIN reply "already staged"): same fixes apply.
    test_reset_relay_state();
    g_fake_after_unknown_slot_polls = 3;
    run_staged_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_DONE);
    CHECK(strstr(st.last_error, "and is ready") != NULL);

    test_reset_relay_state();
    g_fake_status_after.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    g_fake_status_after.diag_trip_reason = 6;
    g_fake_status_after.diag_trip_mask = 0x0020;
    run_staged_relay();
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "NOT ready") != NULL);
}

static void test_begin_staged_pending_reboots_without_push(void)
{
    test_reset_relay_state();
    run_staged_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_DONE);
    CHECK(g_fake_reboot_calls == 1);
    CHECK(g_fake_armed_during_reboot && !g_fake_armed);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_DATA) == 0);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_ABORT) == 0);
    CHECK(strstr(st.last_error, "flat image") == NULL);
    CHECK(strstr(st.last_error, "rebooted into the new slot and is ready") != NULL);
}

static void test_begin_staged_pending_gated_while_firing(void)
{
    test_reset_relay_state();
    g_fake_profile_running = true;
    run_staged_relay();
    CHECK(g_fake_reboot_calls == 0 && g_fake_arm_calls == 0);
    test_reset_relay_state();
    g_fake_autotune_running = true;
    run_staged_relay();
    CHECK(g_fake_reboot_calls == 0 && g_fake_arm_calls == 0);
}

static void test_begin_staged_pending_back_on_old_slot_fails(void)
{
    test_reset_relay_state();
    g_fake_status_after.pico_active_slot_is_b = g_fake_status_before.pico_active_slot_is_b;
    run_staged_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
}

static void test_begin_deferrals_are_flagged(void)
{
    ota_pico_relay_status_t st;
    // OTA review L5: the Pico's running slot is unconfirmed -> a deferral (no attempt budget), not a failure.
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED_CONFIRM_PENDING, 0, 0, NULL);
    run_relay(500);
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(st.deferred && !st.begin_accepted); // MED-3: a deferral never counts as an accepted BEGIN
    CHECK(strstr(st.last_error, "not confirmed yet") != NULL);
    CHECK(g_ota_http_update_end_calls == 1);

    // Relay closed / trip pending alone: the kiln is not idle -> deferral.
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED, SAFETY_LINK_UPDATE_ERR_RELAY_CLOSED, 0, NULL);
    run_relay(500);
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED && st.deferred && !st.begin_accepted);
    // MED-3: a legacy old-gate Pico refuses on temperature (TOO_HOT): that is a deferral too, never a spent attempt.
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED, SAFETY_LINK_UPDATE_ERR_TOO_HOT, 0, NULL);
    run_relay(500);
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED && st.deferred && !st.begin_accepted);
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED, SAFETY_LINK_UPDATE_ERR_TRIP_PENDING, 0, NULL);
    run_relay(500);
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED && st.deferred);

    // A real refusal (header rejected) is a failure that spends budget.
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED, SAFETY_LINK_UPDATE_ERR_HEADER_INVALID, 0, NULL);
    run_relay(500);
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED && !st.deferred && !st.begin_accepted);
    // Relay closed together with a real error is not purely a deferral.
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED,
                     SAFETY_LINK_UPDATE_ERR_RELAY_CLOSED | SAFETY_LINK_UPDATE_ERR_HEADER_INVALID, 0, NULL);
    run_relay(500);
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED && !st.deferred);
}

static void test_post_install_reboot_gated_while_firing_is_deferral(void)
{
    // The install finished but a firing started: only the reboot waits for idle -> a deferral (re-evaluated, no budget).
    test_reset_relay_state();
    g_fake_profile_running = true;
    run_staged_relay();
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED && st.deferred);
}

static void test_erase_progress_moves_the_bar(void)
{
    // OTA review L2: the Pico reports sectors done/total while erasing; the bar must not sit at 0 %.
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_ERASING, 0, 0, NULL); // BEGIN reply
    fake_status_push(SAFETY_LINK_UPDATE_STATE_ERASING, 0, 0, NULL);
    g_status_queue[g_status_queue_len - 1].total_chunks = 32;
    g_status_queue[g_status_queue_len - 1].received_chunks = 16;
    // queue then exhausted: the RECEIVING wait times out, leaving the last progress value behind
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(st.percent == 5); // 16/32 of the 10 % erase span
    CHECK(st.begin_accepted); // MED-3: ERASING seen => the attempt is recordable
}

static void test_begin_overlap(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED_RUNNING_IMAGE_OVERLAP, SAFETY_LINK_UPDATE_ERR_INTERNAL, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "overwrite its running flat image") != NULL);
    CHECK(!st.begin_accepted); // refused: nothing to record
    CHECK(g_ota_http_update_end_calls == 1);
}

// --- ERASING phase failure transitions -------------------------------

static void test_erase_timeout(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_ERASING, 0, 0, NULL); // BEGIN reply
    // queue exhausted -- the RECEIVING wait after ERASING times out
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "did not confirm RECEIVING") != NULL);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_ABORT) == 1);
}

static void test_erase_then_overlap(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_ERASING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED_RUNNING_IMAGE_OVERLAP, SAFETY_LINK_UPDATE_ERR_INTERNAL, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "overwrite its running flat image") != NULL);
}

static void test_erase_then_wrong_state(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_ERASING, 0, 0, NULL);
    // VERIFYING is neither in the erase-wait's accept mask (RECEIVING only)
    // nor one of relay_wait_for_states()'s terminal states, so it would never
    // make that wait return early -- REJECTED_SLOT_LINKAGE IS terminal and is
    // not specially handled in the erase-wait block, so it falls into the
    // "did not reach RECEIVING" else branch instead.
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REJECTED_SLOT_LINKAGE, SAFETY_LINK_UPDATE_ERR_INTERNAL, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "did not reach RECEIVING") != NULL);
}

// --- Retransmission rounds --------------------------------------------

// A gap is named once, then reported clear -- verifies the gap chunk is
// actually resent (checkable via the fake send-frame history) before
// proceeding to UPDATE_END.
static void test_retransmit_resends_named_gap(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL); // BEGIN reply, no erase
    uint16_t gaps[1] = { 0 };                                          // chunk index 0 missing
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 1, gaps);  // round 1: 1 gap
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);  // round 2: 0 gaps -- proceed
    fake_status_push(SAFETY_LINK_UPDATE_STATE_COMPLETE, 0, 0, NULL);   // UPDATE_END reply

    int sent_before = fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_DATA);
    run_relay(100); // one chunk (100 < UPDATE_CHUNK_LEN=248), so sequential pass sends exactly 1 UPDATE_DATA
    int sent_after = fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_DATA);

    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_DONE);
    // 1 sequential-pass send + 1 gap-retransmit resend of chunk 0 == 2 total.
    CHECK((sent_after - sent_before) == 2);
}

// No reply during a retransmit round is NOT fatal -- the loop continues to
// the next round rather than aborting on one missed cycle.
static void test_retransmit_missed_round_not_fatal(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL); // BEGIN reply

    // relay_wait_for_states() polls once, then vTaskDelay(RELAY_STATUS_POLL_MS)
    // if it misses, until now_ms() >= deadline. Each poll -- hit or miss --
    // consumes one queued entry (via the fake FIFO), so round 1's ENTIRE
    // RELAY_GAP_ROUND_WAIT_MS window must be fed stale (rejected-by-age)
    // entries, or a later poll would simply pick up round 2's real entry
    // early -- which is what the previous (vacuous) version of this test
    // actually did: it queued only one dummy slot, round 1 consumed it,
    // found the queue "empty" only by luck of ordering, and round 2's own
    // entry got grabbed by round 1 on the very next poll instead, so
    // `!got` (ota_pico_relay.c's `if (!got) { ... continue; }`) was never
    // reached. The number of polls before timeout is
    // ceil(RELAY_GAP_ROUND_WAIT_MS / RELAY_STATUS_POLL_MS) + 1 (the last
    // poll's own status check still runs, and still must miss, before the
    // deadline check after it returns false) -- push exactly that many
    // stale entries so round 1 is stale-fed for its whole window and
    // nothing is left over for round 2 to consume early.
    uint32_t stale_needed =
        (RELAY_GAP_ROUND_WAIT_MS + RELAY_STATUS_POLL_MS - 1u) / RELAY_STATUS_POLL_MS + 1u;
    for (uint32_t i = 0; i < stale_needed; i++) {
        fake_status_push_stale();
    }
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL); // round 2: 0 gaps
    fake_status_push(SAFETY_LINK_UPDATE_STATE_COMPLETE, 0, 0, NULL);  // UPDATE_END reply

    run_relay(500);

    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_DONE);
    // The whole queue (BEGIN + every stale entry + round-2 reply +
    // UPDATE_END reply) was consumed with nothing left over -- proves
    // round 1 genuinely timed out consuming ONLY stale entries (reaching
    // `!got -> continue`), rather than round 2's real entry being consumed
    // by round 1 itself, and that round 2 (not round 1) is what actually
    // supplied the 0-gaps reply that let the relay proceed to UPDATE_END.
    CHECK(g_status_queue_pos == g_status_queue_len);
    CHECK(g_status_queue_len == (int)(1u + stale_needed + 2u));
}

static void test_retransmit_failed_mid_update(void)
{
    // Models a Pico reboot mid-update: the link starts replying FAILED
    // partway through retransmission.
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL); // BEGIN reply
    uint16_t gaps[1] = { 0 };
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 1, gaps);       // round 1: 1 gap
    fake_status_push(SAFETY_LINK_UPDATE_STATE_FAILED, SAFETY_LINK_UPDATE_ERR_INTERNAL, 0, NULL); // round 2: FAILED

    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "FAILED during retransmission") != NULL);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_ABORT) == 1);
}

static void test_retransmit_overlap(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED_RUNNING_IMAGE_OVERLAP, SAFETY_LINK_UPDATE_ERR_INTERNAL, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "overwrite its running flat image") != NULL);
}

// Exhausting RELAY_MAX_RETRANSMIT_ROUNDS without ever reaching 0 gaps:
// every round is queued with a nonzero gap count, so relay proceeds straight
// to UPDATE_END with the image still incomplete.
static void test_retransmit_exhausted_rounds(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL); // BEGIN reply
    uint16_t gaps[1] = { 0 };
    // Push one extra gap entry beyond RELAY_MAX_RETRANSMIT_ROUNDS. With a
    // correct loop bound (`round < RELAY_MAX_RETRANSMIT_ROUNDS`) the loop
    // runs exactly RELAY_MAX_RETRANSMIT_ROUNDS times and this extra entry is
    // left over for UPDATE_END's own wait to consume (and reject, since it
    // only accepts COMPLETE) -- no extra resend results. An off-by-one-high
    // loop bound (e.g. `round <= RELAY_MAX_RETRANSMIT_ROUNDS`) instead
    // consumes this entry as one more retransmit round, resending chunk 0
    // again and changing the resend count asserted below -- without this
    // extra entry, that mutation was indistinguishable, since the extra
    // round would just find the queue empty and `continue` without
    // resending (the gap this test used to have).
    for (uint32_t r = 0; r < RELAY_MAX_RETRANSMIT_ROUNDS + 1u; r++) {
        fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 1, gaps); // never reaches 0
    }
    // After RELAY_MAX_RETRANSMIT_ROUNDS rounds, the loop falls through to
    // UPDATE_END regardless of outcome. UPDATE_END's own wait only accepts
    // COMPLETE (RECEIVING/VERIFYING are neither in its accept mask nor one of
    // relay_wait_for_states()'s terminal states), so an image still-incomplete
    // after every round is observed here as UPDATE_END consuming the one
    // leftover queue entry above and still timing out for real ("no reply to
    // UPDATE_END"). A separate "image still incomplete ... gave up" message
    // used to live in the RECEIVING/VERIFYING arm of UPDATE_END's own
    // if/else, but relay_wait_for_states() can never return with `got` true
    // and st.state anything other than COMPLETE or one of its own terminal
    // states, so that arm was unreachable dead code and has been removed.

    int sent_before = fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_DATA);
    run_relay(500); // 500 / UPDATE_CHUNK_LEN(248) => ceil = 3 chunks in the sequential pass
    int sent_after = fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_DATA);

    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "no reply to UPDATE_END") != NULL);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_ABORT) == 1);
    // Pins the actual round count: 3 sequential-pass chunks + one
    // gap-resend of chunk 0 per round, for exactly RELAY_MAX_RETRANSMIT_ROUNDS
    // rounds. A sabotaged loop bound (e.g. `round < 3u` instead of
    // `round < RELAY_MAX_RETRANSMIT_ROUNDS`) changes this count even though
    // the final phase/message stay identical either way -- that insensitivity
    // is exactly what made this test vacuous before this assertion existed.
    CHECK((sent_after - sent_before) == (int)(3 + RELAY_MAX_RETRANSMIT_ROUNDS));
    // BEGIN + RELAY_MAX_RETRANSMIT_ROUNDS per-round entries were consumed by
    // the retransmit loop itself, and the one extra entry pushed above was
    // consumed by UPDATE_END's own wait (and rejected there) -- nothing is
    // left unconsumed.
    CHECK(g_status_queue_pos == g_status_queue_len);
    CHECK(g_status_queue_len == (int)(2 + RELAY_MAX_RETRANSMIT_ROUNDS));
}

// --- UPDATE_END failure transitions -----------------------------------

static void test_end_timeout(void)
{
    // Models link loss mid-transfer: everything up to and including the
    // retransmit rounds succeeds, but nothing ever answers UPDATE_END.
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL); // BEGIN reply
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL); // retransmit round: 0 gaps
    // queue exhausted -- UPDATE_END's wait times out
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "no reply to UPDATE_END") != NULL);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_ABORT) == 1);
    CHECK(g_ota_http_update_end_calls == 1);
}

static void test_end_rejected_slot_linkage(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REJECTED_SLOT_LINKAGE, 0, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "vector table not linked") != NULL);
}

static void test_end_overlap(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_REFUSED_RUNNING_IMAGE_OVERLAP, SAFETY_LINK_UPDATE_ERR_INTERNAL, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "overwrite its running flat image") != NULL);
}

static void test_end_failed(void)
{
    // Models a Pico reboot right at the finish line.
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_FAILED, SAFETY_LINK_UPDATE_ERR_INTERNAL, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "FAILED") != NULL);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_ABORT) == 1);
}

// --- Partition-lookup / size-validation failure paths (before any frame
// is sent at all) --------------------------------------------------------

static void test_partition_missing(void)
{
    test_reset_relay_state();
    g_fake_partition_present = false;
    run_relay(500);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "pico_img partition not found") != NULL);
    CHECK(fake_sent_frames_count_cmd(SAFETY_CMD_UPDATE_BEGIN) == 0); // never reached
    CHECK(g_ota_http_update_end_calls == 1);                        // done: still runs
}

static void test_image_too_large(void)
{
    test_reset_relay_state();
    run_relay(FAKE_PART_SIZE + 1u);
    ota_pico_relay_status_t st;
    ota_pico_relay_get_status(&st);
    CHECK(st.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(strstr(st.last_error, "invalid for pico_img partition") != NULL);
}

// --- Idempotence: re-entering from a terminal state -------------------

static void test_idempotent_reentry_after_done(void)
{
    test_reset_relay_state();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_COMPLETE, 0, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st1;
    ota_pico_relay_get_status(&st1);
    CHECK(st1.phase == OTA_PICO_RELAY_PHASE_DONE);
    CHECK(s_relay_running == false); // cleared -- a second attempt is not refused

    // Second attempt, fresh queue, should run cleanly from scratch.
    fake_status_reset();
    g_sent_frames_count = 0;
    fake_reboot_reset();
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_COMPLETE, 0, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st2;
    ota_pico_relay_get_status(&st2);
    CHECK(st2.phase == OTA_PICO_RELAY_PHASE_DONE);
    CHECK(g_ota_http_update_end_calls == 2); // exactly once per attempt, both attempts counted
}

static void test_idempotent_reentry_after_failed(void)
{
    test_reset_relay_state();
    // First attempt fails at UPDATE_BEGIN (timeout).
    run_relay(500);
    ota_pico_relay_status_t st1;
    ota_pico_relay_get_status(&st1);
    CHECK(st1.phase == OTA_PICO_RELAY_PHASE_FAILED);
    CHECK(s_relay_running == false);

    // A second attempt right after a FAILED terminal state must not be
    // refused by ota_pico_relay_start()'s own concurrency guard.
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_RECEIVING, 0, 0, NULL);
    fake_status_push(SAFETY_LINK_UPDATE_STATE_COMPLETE, 0, 0, NULL);
    run_relay(500);
    ota_pico_relay_status_t st2;
    ota_pico_relay_get_status(&st2);
    CHECK(st2.phase == OTA_PICO_RELAY_PHASE_DONE);
}

// ota_pico_relay_start()'s own guard: a call while s_relay_running is
// already true (simulated directly, since the host stub never actually
// runs a concurrent task) is refused.
static void test_start_refuses_while_running(void)
{
    test_reset_relay_state();
    s_relay_running = true;
    bool started = ota_pico_relay_start(&g_fake_link, 500, 0x1u, NULL, NULL);
    CHECK(started == false);
}

// AUDIT_LOGSTORE_TIME LOW-3: the wait timeout is an unsigned elapsed test, so a wait that
// STARTS just below the 2^32 ms tick wrap neither expires at once (since+timeout wraps to a
// small deadline) nor runs past its timeout.
static void test_wait_for_states_tick_wrap(void)
{
    static const uint32_t starts[] = { 0xFFFFFFFFu - 500u, 0x7FFFFFFFu - 500u, 0xFFFFFFFFu - 4999u };
    for (unsigned i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
        test_reset_relay_state();
        g_ota_pico_relay_fake_ticks = starts[i];
        fake_status_push_stale(); // consumed without the clock moving: first poll misses
        fake_status_push(SAFETY_LINK_UPDATE_STATE_COMPLETE, 0, 0, NULL);
        safety_link_update_status_t out;
        memset(&out, 0, sizeof(out));
        bool ok = relay_wait_for_states(NULL, starts[i], 5000u, 1u << SAFETY_LINK_UPDATE_STATE_COMPLETE, &out);
        CHECK(ok); // spurious immediate timeout at the wrap would return false here
        CHECK(out.state == SAFETY_LINK_UPDATE_STATE_COMPLETE);
    }

    // A wait whose window straddles the wrap still times out after ~timeout, not 49.7 days.
    test_reset_relay_state();
    g_ota_pico_relay_fake_ticks = 0xFFFFFFFFu - 100u;
    {
        safety_link_update_status_t out;
        for (int k = 0; k < 4; k++) {
            fake_status_push_stale();
        }
        bool ok = relay_wait_for_states(NULL, 0xFFFFFFFFu - 100u, 5000u, 1u << SAFETY_LINK_UPDATE_STATE_COMPLETE, &out);
        CHECK(!ok);
    }
}

int main(void)
{
    test_happy_path_with_erase();
    test_happy_path_no_erase();
    test_reboot_after_complete_ready();
    test_reboot_skipped_while_firing();
    test_reboot_refused_not_failure_and_disarms();
    test_s7_released_defers_reboot();
    test_s7_persist_image_sends_reboot_with_estop_released();
    test_begin_hook_runs_before_data_and_failure_stops_run();
    test_reboot_never_comes_back_fails();
    test_reboot_back_on_old_slot_fails();
    test_reboot_seq_before_slot_not_false_failure();
    test_reboot_s6a_still_latched_not_ok();
    test_progress_is_monotonic_and_task_registered();
    test_reboot_reports_still_latched_trip();
    test_reboot_refused_over_latched_trip();
    test_estop_pressed_update_succeeds();
    test_trip_mask_allows_begin();
    test_reboot_no_reply_but_rebooted_is_ready();
    test_reboot_no_reply_not_rebooted_fails();
    test_reboot_late_s6a_then_clean_is_ready();
    test_reboot_real_trip_does_not_wait_full_settle();
    test_begin_timeout();
    test_begin_refused_crc_mismatch();
    test_begin_failed();
    test_begin_aborted();
    test_begin_overlap();
    test_begin_deferrals_are_flagged();
    test_post_install_reboot_gated_while_firing_is_deferral();
    test_erase_progress_moves_the_bar();
    test_begin_staged_pending_reboots_without_push();
    test_begin_staged_reboot_covers_stale_slot_and_s6a();
    test_begin_staged_pending_gated_while_firing();
    test_begin_staged_pending_back_on_old_slot_fails();
    test_erase_timeout();
    test_erase_then_overlap();
    test_erase_then_wrong_state();
    test_retransmit_resends_named_gap();
    test_retransmit_missed_round_not_fatal();
    test_wait_for_states_tick_wrap();
    test_retransmit_failed_mid_update();
    test_retransmit_overlap();
    test_retransmit_exhausted_rounds();
    test_end_timeout();
    test_end_rejected_slot_linkage();
    test_end_overlap();
    test_end_failed();
    test_partition_missing();
    test_image_too_large();
    test_idempotent_reentry_after_done();
    test_idempotent_reentry_after_failed();
    test_start_refuses_while_running();

    printf("test_ota_pico_relay: %d/%d checks passed\n", g_tests - g_failures, g_tests);
    return g_failures == 0 ? 0 : 1;
}
