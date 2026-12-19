#include "saftyfw_image_identity_record.h"

#include "config_store.h"
#include "kilnlink/kilnlink_version.h" /* KILNLINK_PROTOCOL_VERSION -- link_protocol_version below */
#include "saftyfw_build_info.h"

/* Populated entirely from generated/compile-time constants: no runtime
 * initialisation, so the bytes sit in .rodata inside the slot image exactly
 * as the ESP will read them back out of the `pico_img` staging partition.
 *
 * A CRC over the record would be the obvious integrity field, but it cannot
 * be computed in a C initialiser -- hence the magic0/magic1/magic_end
 * triple the shared header describes instead. The image's real integrity
 * check is the end-to-end CRC-32 the update path already performs over the
 * whole image. */
static const char k_commit[] = SAFTYFW_GIT_COMMIT;

typedef char saftyfw_image_identity_commit_fits
    [((sizeof(k_commit) - 1u) <= SAFTYFW_IMAGE_IDENTITY_COMMIT_MAX) ? 1 : -1];

static const saftyfw_image_identity_t k_identity = {
    .magic0 = SAFTYFW_IMAGE_IDENTITY_MAGIC0,
    .magic1 = SAFTYFW_IMAGE_IDENTITY_MAGIC1,
    .record_version = SAFTYFW_IMAGE_IDENTITY_RECORD_VERSION,
    .dirty = (SAFTYFW_GIT_DIRTY) ? 1u : 0u,
    .commit_len = (uint8_t)(sizeof(k_commit) - 1u),
    .commit = SAFTYFW_GIT_COMMIT,
    .config_format_version = (uint16_t)CONFIG_STORE_FORMAT_VERSION,
    .link_protocol_version = (uint16_t)KILNLINK_PROTOCOL_VERSION,
    .magic_end = SAFTYFW_IMAGE_IDENTITY_MAGIC_END,
};

/* SCRATCH LAYOUT RULE: SAFTYFW_IMAGE_CAP_S7_PERSIST promises the watchdog-scratch S7 restore format (boot_reason.c:
 * regs 0/1, 'SAFT' magic, boot_reason.h REBOOT_LATCHED_FLAG 0x100, restored in main.c before the scheduler). Any change
 * to that layout needs a NEW capability bit (images with the old layout must not claim the new one, and older images
 * must not be trusted to read it). test/check_saftyfw_s7_cap_wiring.ps1 pins the current layout.
 *
 * record_version 3: the same identity plus capability flags (see saftyfw_image_identity.h). Emitted IN ADDITION
 * to the v2 record above so ESP firmware that only knows v2 keeps finding what it expects.
 *
 * SAFTYFW_IMAGE_CAP_S7_PERSIST: this image restores a latched S7 across a software reboot. Verified in this tree:
 * boot_reason.c boot_reason_latch_trip() writes an S7 latch flagged into the watchdog scratch registers,
 * boot_reason_mark_deliberate_reboot() re-marks it at every deliberate reboot, main.c reads it back with
 * boot_reason_estop_latched_at_reboot() and calls safety_core_restore_estop_latch(), which re-latches S7 through
 * the normal trip path regardless of GPIO9. Pinned by test_update_task_reboot_policy.c. Never set this bit
 * without that path (an image that sets it but does not restore S7 would let an update erase the latch). */
static const saftyfw_image_identity_v3_t k_identity_v3 = {
    .magic0 = SAFTYFW_IMAGE_IDENTITY_MAGIC0,
    .magic1 = SAFTYFW_IMAGE_IDENTITY_MAGIC1,
    .record_version = SAFTYFW_IMAGE_IDENTITY_RECORD_VERSION_V3,
    .dirty = (SAFTYFW_GIT_DIRTY) ? 1u : 0u,
    .commit_len = (uint8_t)(sizeof(k_commit) - 1u),
    .commit = SAFTYFW_GIT_COMMIT,
    .config_format_version = (uint16_t)CONFIG_STORE_FORMAT_VERSION,
    .link_protocol_version = (uint16_t)KILNLINK_PROTOCOL_VERSION,
    .capability_flags = SAFTYFW_IMAGE_CAP_S7_PERSIST,
    .magic_end = SAFTYFW_IMAGE_IDENTITY_MAGIC_END,
};

#if SAFTYFW_BENCH_ONLY_OPTIONS
/* L-2: present in the image ONLY for bench builds; KilnFW's embed guard scans the slot bins for it. */
static const char k_bench_marker[] = "KILNCTL_BENCH_ONLY_IMAGE:" SAFTYFW_BENCH_ONLY_OPTION_NAMES;
#endif

const saftyfw_image_identity_t *saftyfw_image_identity_get(void)
{
#if SAFTYFW_BENCH_ONLY_OPTIONS
    (void)*(const volatile char *)k_bench_marker; /* keep it through --gc-sections */
#endif
    /* Keep the v3 object through --gc-sections: the ESP scans the slot image for it. */
    (void)*(const volatile uint8_t *)&k_identity_v3;
    return &k_identity;
}

const saftyfw_image_identity_v3_t *saftyfw_image_identity_v3_get(void)
{
    return &k_identity_v3;
}
