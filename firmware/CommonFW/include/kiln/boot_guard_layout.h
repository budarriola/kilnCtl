// boot_guard_layout.h -- the stored boot_guard record's layout, constants only.
// KilnFW's persist/boot_guard.c writes it (boot_guard_record_t, with
// _Static_asserts against these values); KilnFW_recovery's
// recovery_image_check.c decodes the same 12 bytes by hand, and recovery_http.c
// and recovery_lcd.c read and erase it by namespace and key. A change here is a
// change of the stored record.
#ifndef KILN_BOOT_GUARD_LAYOUT_H
#define KILN_BOOT_GUARD_LAYOUT_H

#define BOOT_GUARD_NVS_NAMESPACE "kiln_cfg"
#define BOOT_GUARD_NVS_KEY "bootguard"

/* Bumped whenever the layout below changes. */
#define BOOT_GUARD_RECORD_VERSION 1

#define BOOT_GUARD_REC_LEN 12u
#define BOOT_GUARD_REC_OFF_VERSION 0u
#define BOOT_GUARD_REC_OFF_COUNT 4u
#define BOOT_GUARD_REC_OFF_CRC 8u /* CRC-32 over bytes [0, BOOT_GUARD_REC_OFF_CRC) */

#endif
