/* kilnlink_update.h -- the Pico update protocol's shared constants
 * (UPDATE_PROTOCOL.md). Constants only: no types, no functions, no state, so
 * every side can include it, including the bare-metal bootloader.
 *
 * Users: SaftyFW src/update/image_header.h and received_ranges.h,
 * SaftyFW bootloader/recovery_update.c, KilnFW net/ota_pico_relay.c,
 * safety/safety_link.h, common/uart_task_ids.h and
 * KilnFW_recovery/main/recovery_pico_proto.h. Each keeps its own local names
 * as aliases of these values. CommonFW/test/test_update_constants.c pins every
 * value; a change here is a wire-protocol change.
 */
#ifndef KILNLINK_UPDATE_H
#define KILNLINK_UPDATE_H

/* Command ids (SAFETY_CMD_UPDATE_*). */
#define KILNLINK_UPDATE_CMD_BEGIN  0x10u
#define KILNLINK_UPDATE_CMD_DATA   0x11u
#define KILNLINK_UPDATE_CMD_END    0x12u
#define KILNLINK_UPDATE_CMD_ABORT  0x13u
#define KILNLINK_UPDATE_CMD_STATUS 0x14u

/* Addressing (LINK_PROTOCOL.md section 3). */
#define KILNLINK_UPDATE_DEVICE_ESP     0u
#define KILNLINK_UPDATE_DEVICE_SAFETY  2u
#define KILNLINK_UPDATE_TASK_ID_SAFETY 7u

/* UPDATE_BEGIN payload. */
#define KILNLINK_UPDATE_IMAGE_MAGIC       0x53414655u /* "SAFU" */
#define KILNLINK_UPDATE_IMAGE_VERSION     1u
#define KILNLINK_UPDATE_IMAGE_TARGET_RP2040 1u
#define KILNLINK_UPDATE_BEGIN_HEADER_LEN  36u
#define KILNLINK_UPDATE_VERSION_LEN       16u

/* UPDATE_DATA image bytes per frame (after the 4-byte offset). */
#define KILNLINK_UPDATE_CHUNK_LEN 248u

/* UPDATE_STATUS reply. */
#define KILNLINK_UPDATE_STATUS_HEADER_LEN 16u
#define KILNLINK_UPDATE_STATUS_MAX_GAPS   32u
#define KILNLINK_UPDATE_STATUS_SLOT_TRAILER_LEN 2u
#define KILNLINK_UPDATE_STATUS_SLOT_UNKNOWN     0xFFu

/* RP2040 flash and RAM layout seen by the update (bootloader/flash_layout.h). */
#define KILNLINK_UPDATE_SLOT_SIZE     0x000D0000u
#define KILNLINK_UPDATE_XIP_BASE      0x10000000u
#define KILNLINK_UPDATE_SLOT_A_OFFSET 0x00011000u
#define KILNLINK_UPDATE_SLOT_B_OFFSET 0x000E1000u
#define KILNLINK_UPDATE_SRAM_BASE     0x20000000u
#define KILNLINK_UPDATE_SRAM_END      0x20042000u

#endif
