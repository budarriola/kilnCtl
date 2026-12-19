#pragma once
/* The persisted DONE result of an all-zones autotune (docs/AUTOTUNE_ALL_ZONES.md): written ONCE when the run reaches DONE, so an ESP
 * reboot, brown-out or OTA between DONE and Accept does not lose a 12-16 h run. One cfg file, "<4-byte rev><az_persist_rec_t>" via
 * pref_cfg_fs.h. Everything Accept validates is in it (tuned set, per-zone signatures, flags, per-zone results, fit context), under a
 * magic/version/length/CRC32 header. The restore (autotune_engine_allzones.c) re-checks the signatures against the live zones config
 * and drops the file when they differ, so a stale record is never acceptable. The pure half (seal/validate) is inline here so the
 * engine host tests link no storage; the store half (autotune_az_persist.c) hops its flash write onto bx_flash_worker. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "autotune_engine.h"

#define AZ_PERSIST_FILE_PATH "at_az_res.bin" /* 13 chars, inside CFG_FS_MAX_NAME */
#define AZ_PERSIST_MAGIC 0x315A5041u         /* "APZ1" little endian */
#define AZ_PERSIST_VERSION 1u

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t body_len; /* bytes after this 12-byte header */
    uint32_t crc;      /* CRC32 of the body */
    /* body */
    uint32_t saved_at_s; /* wall-clock seconds at DONE (0 = the clock was not synced) */
    uint8_t tuned_mask;
    uint8_t pad[3];
    uint32_t sig[3]; /* autotune_az_zone_sig at the run's start, compared on restore and again by Accept */
    uint32_t flags;  /* AUTOTUNE_AZ_FLAG_* (Accept refuses AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS) */
    uint32_t dwell_s, cp_s;
    float t_test_c, t_amb_c, t_cp_c;
    float k_i[3], w_i[3], kprime_dwell[3], l_meas_s[3], u_cp[3];
    az_result_t res[3];
} az_persist_rec_t;

#define AZ_PERSIST_HDR_LEN 12u

static inline uint32_t az_persist_crc32(const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= b[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

/* Fills the header of a record whose body is complete. */
static inline void az_persist_seal(az_persist_rec_t *r)
{
    r->magic = AZ_PERSIST_MAGIC;
    r->version = (uint16_t)AZ_PERSIST_VERSION;
    r->body_len = (uint16_t)(sizeof(*r) - AZ_PERSIST_HDR_LEN);
    r->crc = az_persist_crc32((const uint8_t *)r + AZ_PERSIST_HDR_LEN, sizeof(*r) - AZ_PERSIST_HDR_LEN);
}

/* Structure only (no live-config comparison): size, magic, version, length, CRC, a non-empty tuned set. */
static inline bool az_persist_valid(const az_persist_rec_t *r, size_t len)
{
    if (r == NULL || len != sizeof(*r)) return false;
    if (r->magic != AZ_PERSIST_MAGIC || r->version != AZ_PERSIST_VERSION) return false;
    if (r->body_len != sizeof(*r) - AZ_PERSIST_HDR_LEN) return false;
    if (r->crc != az_persist_crc32((const uint8_t *)r + AZ_PERSIST_HDR_LEN, sizeof(*r) - AZ_PERSIST_HDR_LEN)) return false;
    return r->tuned_mask != 0u && (r->tuned_mask & ~0x07u) == 0u;
}

/* Store half (autotune_az_persist.c; host tests fake it). write/erase run the flash access on bx_flash_worker via flash_hop_run and
 * block until done: call with NO lock held. read returns true with the raw bytes of a present file of the right size (validate it). */
bool autotune_az_persist_write(const az_persist_rec_t *r);
bool autotune_az_persist_read(az_persist_rec_t *out);
bool autotune_az_persist_erase(void);
