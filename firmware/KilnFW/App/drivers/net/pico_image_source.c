#include "esp_attr.h" /* EXT_RAM_BSS_ATTR (RAM-04, 2026-10-16: task-only data, no ISR/DMA/cache-off access) */
#include "pico_image_source.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"

#include "ota_image_crc.h"
#include "ota_pico_relay.h" /* ota_pico_img_partition() */
#include "pico_image_manifest.h"

static const char *TAG = "pico_img_src";

/* Both multiples of 4, which is what keeps every scan window's start at a
 * 4-byte-aligned IMAGE offset -- saftyfw_image_identity_find()'s documented
 * precondition. The chunk is modest on purpose: this buffer is static (see
 * the header's note on why it cannot be a local), and 1 KB is plenty to
 * amortise esp_partition_read() over a ~200 KB image. */
#define SCAN_CHUNK 1024u
#define SCAN_CARRY SAFTYFW_IMAGE_IDENTITY_SCAN_OVERLAP /* 60 */

typedef char pico_image_source_align_check
    [((SCAN_CHUNK % 4u) == 0u && (SCAN_CARRY % 4u) == 0u) ? 1 : -1];

/* Carry region first, then the freshly-read chunk: the scan window is the
 * tail of the previous chunk followed by this one, so a record straddling a
 * chunk boundary is still seen whole exactly once. */
static EXT_RAM_BSS_ATTR uint8_t s_scan_buf[SCAN_CARRY + SCAN_CHUNK];

static void set_reason(pico_image_source_info_t *out, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(out->reason, sizeof(out->reason), fmt, ap);
    va_end(ap);
}

/* The first valid v2 and v3 records found by scan_image(). Static (PSRAM, task-only): the relay task calls
 * pico_image_source_staged_caps() on a stack already at its budget ceiling, so no 124 B of locals there. Same
 * single-caller rule as s_scan_buf above. */
static EXT_RAM_BSS_ATTR saftyfw_image_identity_t s_ident;
static EXT_RAM_BSS_ATTR saftyfw_image_identity_v3_t s_id3;

/* Reads part[0..length) once in SCAN_CHUNK pieces (with SCAN_CARRY overlap), looking for the first valid v2 and v3
 * records (into s_ident / s_id3) and, when want_crc, folding the CRC-32 over every byte exactly once. On a read
 * failure returns the error and the offset in *fail_pos. */
static esp_err_t scan_image(const esp_partition_t *part, uint32_t length, bool want_crc, uint32_t *crc_out,
                            bool *found2, bool *found3, uint32_t *fail_pos)
{
    uint32_t crc = OTA_IMAGE_CRC32_INIT;
    bool f2 = false;
    bool f3 = false;
    size_t carry = 0; /* bytes of the previous chunk currently at s_scan_buf[0..carry) */
    uint32_t pos = 0;

    while (pos < length) {
        size_t want = length - pos;
        if (want > SCAN_CHUNK) {
            want = SCAN_CHUNK;
        }
        esp_err_t err = esp_partition_read(part, pos, s_scan_buf + carry, want);
        if (err != ESP_OK) {
            *fail_pos = pos;
            return err;
        }
        if (want_crc) {
            crc = ota_image_crc32_update(crc, s_scan_buf + carry, want);
        }
        if (!f2) {
            f2 = saftyfw_image_identity_find(s_scan_buf, carry + want, &s_ident);
        }
        if (!f3) {
            /* record_version 3 (capability flags) sits beside the v2 record; its absence (an older image) just
             * leaves capability_flags 0 -- never an error. */
            f3 = saftyfw_image_identity_find_v3(s_scan_buf, carry + want, &s_id3);
        }
        pos += (uint32_t)want;

        /* Keep the tail for the next window. A chunk shorter than the carry
         * (only possible on a tiny image) simply carries everything it has;
         * memmove, not memcpy -- the regions overlap whenever
         * carry + want < 2 * SCAN_CARRY. */
        size_t have = carry + want;
        size_t keep = (have < SCAN_CARRY) ? have : SCAN_CARRY;
        memmove(s_scan_buf, s_scan_buf + (have - keep), keep);
        carry = keep;
    }
    if (crc_out != NULL) {
        *crc_out = crc;
    }
    *found2 = f2;
    *found3 = f3;
    return ESP_OK;
}

/* The ONE place the capability flags are granted: both records found and the v3 one matches the v2 one. */
static uint32_t scan_caps(bool f2, bool f3)
{
    return (f2 && f3 && saftyfw_image_identity_v3_matches_v2(&s_ident, &s_id3)) ? s_id3.capability_flags : 0u;
}

uint32_t pico_image_source_staged_caps(uint32_t length)
{
    const esp_partition_t *part = ota_pico_img_partition();
    if (part == NULL || length == 0u || length > part->size) {
        return 0u;
    }
    bool f2 = false;
    bool f3 = false;
    uint32_t fail_pos = 0;
    if (scan_image(part, length, false, NULL, &f2, &f3, &fail_pos) != ESP_OK) {
        return 0u;
    }
    return scan_caps(f2, f3);
}

bool pico_image_source_describe(pico_image_source_info_t *out)
{
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    uint32_t length = 0;
    uint32_t expect_crc = 0;
    if (!pico_image_manifest_load(&length, &expect_crc)) {
        /* No image was ever staged on this board. Not a fault, and
         * deliberately NOT a reason string: there is nothing wrong to
         * report. */
        return false;
    }
    out->manifest_present = true;
    out->image_length = length;
    out->image_crc32 = expect_crc;

    const esp_partition_t *part = ota_pico_img_partition();
    if (part == NULL) {
        set_reason(out, "no pico_img partition on this board");
        ESP_LOGE(TAG, "%s", out->reason);
        return true;
    }
    if (length > part->size) {
        set_reason(out, "manifest length %lu exceeds pico_img (%lu)", (unsigned long)length,
                   (unsigned long)part->size);
        ESP_LOGE(TAG, "%s", out->reason);
        return true;
    }

    /* One pass: CRC over the image's real byte stream (each byte exactly
     * once, chunk boundaries irrelevant -- ota_image_crc.h's contract) while
     * scanning an overlapping window for the identity records. */
    uint32_t crc = 0;
    uint32_t fail_pos = 0;
    bool found = false;
    bool found3 = false;
    esp_err_t err = scan_image(part, length, true, &crc, &found, &found3, &fail_pos);
    if (err != ESP_OK) {
        set_reason(out, "pico_img read failed at %lu: %s", (unsigned long)fail_pos, esp_err_to_name(err));
        ESP_LOGE(TAG, "%s", out->reason);
        return true;
    }
    const uint32_t caps = scan_caps(found, found3);

    if (crc != expect_crc) {
        set_reason(out, "staged image CRC 0x%08lx != recorded 0x%08lx",
                   (unsigned long)crc, (unsigned long)expect_crc);
        ESP_LOGW(TAG, "%s -- the pico_img partition no longer holds the image that was staged",
                 out->reason);
        return true;
    }
    if (!found) {
        /* An image built before this record existed, or one built by a
         * different project. Refusing it is the only safe answer: without an
         * identity there is no way to tell whether pushing it would be an
         * upgrade, a downgrade, or a no-op, and a needless Pico reflash costs
         * a window with the safety processor rebooting. */
        set_reason(out, "staged image carries no build-identity record");
        ESP_LOGW(TAG, "%s -- it cannot be used for an automatic update", out->reason);
        return true;
    }

    memcpy(out->commit, s_ident.commit, s_ident.commit_len);
    out->commit[s_ident.commit_len] = '\0';
    out->commit_len = s_ident.commit_len;
    out->dirty = (s_ident.dirty != 0u);
    out->config_format_version = s_ident.config_format_version;
    out->link_protocol_version = s_ident.link_protocol_version;
    out->capability_flags = caps;
    out->usable = true;
    ESP_LOGI(TAG, "staged SaftyFW image usable: %lu bytes, commit %s%s, config format v%u, link protocol v%u",
             (unsigned long)length, out->commit, out->dirty ? " (dirty)" : "",
             (unsigned)out->config_format_version, (unsigned)out->link_protocol_version);
    return true;
}
