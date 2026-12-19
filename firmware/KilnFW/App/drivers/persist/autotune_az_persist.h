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
#include "esp_err.h"
#include "autotune_engine.h"

#define AZ_PERSIST_FILE_PATH "at_az_res.bin" /* 13 chars, inside CFG_FS_MAX_NAME */
#define AZ_PERSIST_MAGIC 0x315A5041u         /* "APZ1" little endian */
#define AZ_PERSIST_VERSION 2u

/* Layout fingerprint: stored in the record and compared on restore, so a record written by a build whose az_result_t, blocking-flag set or
 * refusal-flag set differed is dropped instead of being read as another layout. NOT the firmware version: a record must survive an OTA that
 * leaves this layout alone. Changing any of the three below changes the fingerprint; the static asserts after the struct pin the sizes so the
 * author is told to bump AZ_PERSIST_VERSION. */
#define AZ_PERSIST_REFUSED_RF_MASK                                                                                                        \
    (AUTOTUNE_AZ_RF_BOUNDS | AUTOTUNE_AZ_RF_NO_DWELL | AUTOTUNE_AZ_RF_REF_REACH | AUTOTUNE_AZ_RF_REF_TEST | AUTOTUNE_AZ_RF_REF_DWELLNONE | \
     AUTOTUNE_AZ_RF_REF_HOLD | AUTOTUNE_AZ_RF_REF_UNSOAKED | AUTOTUNE_AZ_RF_REF_ABORTED | AUTOTUNE_AZ_RF_NO_L | AUTOTUNE_AZ_RF_REF_LOOP_WEAK)
#define AZ_PERSIST_LAYOUT_FP                                                                                                              \
    (((uint32_t)sizeof(az_result_t) * 0x9E3779B1u) ^ ((uint32_t)(AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS) * 0x85EBCA6Bu) ^                         \
     ((uint32_t)(AZ_PERSIST_REFUSED_RF_MASK) * 0xC2B2AE35u))

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t body_len; /* bytes after this 12-byte header */
    uint32_t crc;      /* CRC32 of the body */
    /* body */
    uint32_t saved_at_s; /* wall-clock seconds at DONE (0 = the clock was not synced) */
    uint8_t tuned_mask;
    uint8_t pad[3];
    int32_t cfg_id;      /* the active kiln_cfg id at DONE (kiln_cfg_store_get_active_id): kept for logs only; not compared (save-as-new changes it without changing zones) */
    uint32_t layout_fp;  /* AZ_PERSIST_LAYOUT_FP of the writing build */
    uint32_t zhash[3];   /* per tuned zone: hash of tc type, cal offset, gains and model at DONE (autotune_az_zone_hash) */
    uint32_t sig[3]; /* autotune_az_zone_sig at the run's start, compared on restore and again by Accept */
    uint32_t flags;  /* AUTOTUNE_AZ_FLAG_* (Accept refuses AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS) */
    uint32_t dwell_s, cp_s;
    float t_test_c, t_amb_c, t_cp_c;
    float k_i[3], w_i[3], kprime_dwell[3], l_meas_s[3], u_cp[3];
    az_result_t res[3];
} az_persist_rec_t;

#define AZ_PERSIST_HDR_LEN 12u

_Static_assert(sizeof(az_result_t) == 92u, "az_result_t layout changed: bump AZ_PERSIST_VERSION (persisted records embed it)");
_Static_assert(offsetof(az_result_t, shadow_ti_s) == 88u, "az_result_t layout changed: bump AZ_PERSIST_VERSION (persisted records embed it)");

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
    r->layout_fp = AZ_PERSIST_LAYOUT_FP;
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
    if (r->layout_fp != AZ_PERSIST_LAYOUT_FP) return false;
    if (r->crc != az_persist_crc32((const uint8_t *)r + AZ_PERSIST_HDR_LEN, sizeof(*r) - AZ_PERSIST_HDR_LEN)) return false;
    return r->tuned_mask != 0u && (r->tuned_mask & ~0x07u) == 0u;
}

/* Store half (autotune_az_persist.c; host tests fake it). write/erase/read run the flash access on bx_flash_worker via flash_hop_run and
 * block until done: call with NO lock held. read returns AZP_READ_OK with the raw bytes of a present file of the right size (validate it),
 * AZP_READ_ABSENT for no file, AZP_READ_BAD for a file that is present but unreadable or of another size (the caller erases it), AZP_READ_RETRY when the state could not be determined (no memory / I/O error: keep the file, never erase).
 * Every erase (and a kiln reset's delete) bumps a generation; write(r, gen) is refused when the generation moved since the caller read
 * autotune_az_persist_gen(), so a save queued behind an erase or a factory reset can never recreate the file. */
typedef enum { AZP_READ_ABSENT = 0, AZP_READ_OK = 1, AZP_READ_BAD = 2, AZP_READ_RETRY = 3 } azp_read_t;
bool autotune_az_persist_write(const az_persist_rec_t *r, uint32_t gen);
azp_read_t autotune_az_persist_read(az_persist_rec_t *out);
bool autotune_az_persist_erase(void);
uint32_t autotune_az_persist_gen(void);
esp_err_t autotune_az_persist_erase_for_reset(void); /* kiln_scope_cfg_files.c: bump the generation, then delete the file; ESP_ERR_NOT_FOUND when there was none */
