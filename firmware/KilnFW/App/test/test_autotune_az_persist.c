#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include <string.h>

#include "cfg_fs.h"
#include "stubs/flash_hop_host_stub.h"
#include "autotune_az_persist.h"

/* Real cfg_fs scratch directory (host): the store half of the persisted all-zones result. The engine side is tested in
 * test_autotune_engine_prestart.c against an in-memory fake of these three functions. */
bool uart_bridge_ext_flash_worker_started(void) { return true; }

#ifdef _WIN32
#include <direct.h>
#define AZPT_MKDIR(p) _mkdir(p)
#define AZPT_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define AZPT_MKDIR(p) mkdir((p), 0755)
#define AZPT_RMDIR(p) rmdir(p)
#endif
#include <stdio.h>

static const char *SCRATCH = "cfg_fs_test_az_persist";

static void mount_fresh(void)
{
    cfg_fs_deinit();
    char path[600];
    snprintf(path, sizeof(path), "%s/.tmp/%s", SCRATCH, AZ_PERSIST_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/%s", SCRATCH, AZ_PERSIST_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/.tmp", SCRATCH);
    AZPT_RMDIR(path);
    AZPT_RMDIR(SCRATCH);
    AZPT_MKDIR(SCRATCH);
    (void)cfg_fs_init(SCRATCH, NULL);
}

static bool file_exists(void)
{
    bool e = false;
    return cfg_fs_exists(AZ_PERSIST_FILE_PATH, &e) == ESP_OK && e;
}

static void fill(az_persist_rec_t *r)
{
    memset(r, 0, sizeof(*r));
    r->saved_at_s = 1800000000u;
    r->tuned_mask = 0x05u;
    r->sig[0] = 0x80000103u;
    r->sig[2] = 0x80000204u;
    r->flags = 0x11u;
    r->t_test_c = 1000.0f;
    r->res[0].kind = AUTOTUNE_AZ_RES_FULL;
    r->res[0].kp = 0.02f;
    r->res[2].kind = AUTOTUNE_AZ_RES_QUICK;
    r->res[2].ti_s = 600.0f;
    az_persist_seal(r);
}

static void test_record_header(void)
{
    TEST_SECTION("record: seal/validate accept an intact record, refuse every kind of damage");
    az_persist_rec_t r;
    fill(&r);
    TEST_CHECK(az_persist_valid(&r, sizeof(r)), "an intact record is valid");
    TEST_CHECK(!az_persist_valid(&r, sizeof(r) - 1u), "a short length is invalid");
    az_persist_rec_t b = r;
    b.t_test_c += 1.0f;
    TEST_CHECK(!az_persist_valid(&b, sizeof(b)), "a body change under the stored CRC is invalid");
    b = r;
    b.crc ^= 1u;
    TEST_CHECK(!az_persist_valid(&b, sizeof(b)), "a CRC change is invalid");
    b = r;
    b.layout_fp ^= 1u;
    b.crc = kiln_crc32_le(0u, (const uint8_t *)&b + AZ_PERSIST_HDR_LEN, sizeof(b) - AZ_PERSIST_HDR_LEN);
    TEST_CHECK(!az_persist_valid(&b, sizeof(b)), "B-M3: another layout fingerprint is invalid even with a correct CRC");
    /* atplan: the layout fingerprint is pinned. The value was computed by hand (sizeof(az_result_t) 92, blocking flags 0x01FB6881, refused-RF mask 0x00112FE0) and is the same on the commit before atplan:
     * the new run flags (T_TEST_PLANNED, CP_CLEARED) are in neither list, so a record written before restores after. */
    TEST_CHECK(AZ_PERSIST_LAYOUT_FP == 0x47C3E517u && AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS == 0x01FB6881u, "atplan: the persisted layout fingerprint and the blocking-flag set are unchanged");
    b = r;
    b.version = 99u;
    TEST_CHECK(!az_persist_valid(&b, sizeof(b)), "another version is invalid");
    b = r;
    b.version = 2u;
    TEST_CHECK(AZ_PERSIST_VERSION == 3u && !az_persist_valid(&b, sizeof(b)), "A1: a v2 record (identified on the lag-compensated series) is ignored on restore");
    b = r;
    b.magic ^= 0x100u;
    TEST_CHECK(!az_persist_valid(&b, sizeof(b)), "a wrong magic is invalid");
    b = r;
    b.tuned_mask = 0u;
    az_persist_seal(&b);
    TEST_CHECK(!az_persist_valid(&b, sizeof(b)), "an empty tuned set is invalid even with a correct CRC");
    b.tuned_mask = 0x09u;
    az_persist_seal(&b);
    TEST_CHECK(!az_persist_valid(&b, sizeof(b)), "a tuned bit past zone 3 is invalid");
}

static void test_store_roundtrip(void)
{
    TEST_SECTION("store: write, read back byte for byte, erase");
    mount_fresh();
    az_persist_rec_t r, got;
    fill(&r);
    memset(&got, 0, sizeof(got));
    TEST_CHECK(autotune_az_persist_read(&got) == AZP_READ_ABSENT, "nothing stored yet: read says so");
    TEST_CHECK(autotune_az_persist_write(&r, autotune_az_persist_gen()) && file_exists(), "write creates the file");
    TEST_CHECK(autotune_az_persist_read(&got) == AZP_READ_OK && az_persist_valid(&got, sizeof(got)) && memcmp(&got, &r, sizeof(r)) == 0, "the read-back record equals the one written");
    r.flags = 0x1u;
    az_persist_seal(&r);
    TEST_CHECK(autotune_az_persist_write(&r, autotune_az_persist_gen()) && autotune_az_persist_read(&got) == AZP_READ_OK && got.flags == 0x1u, "a second write replaces the first");
    TEST_CHECK(autotune_az_persist_erase() && !file_exists() && autotune_az_persist_read(&got) == AZP_READ_ABSENT, "erase removes the file");
    TEST_CHECK(autotune_az_persist_erase(), "erasing nothing is not an error");
}

static void test_store_damage(void)
{
    TEST_SECTION("store: a file damaged on flash reads but fails validation; a wrong-size file does not read");
    mount_fresh();
    az_persist_rec_t r, got;
    fill(&r);
    TEST_CHECK(autotune_az_persist_write(&r, autotune_az_persist_gen()), "write");
    /* rewrite the same file with one body byte flipped (the 4-byte rev stays) */
    uint8_t buf[sizeof(az_persist_rec_t) + 8];
    size_t len = 0;
    TEST_CHECK(cfg_fs_read(AZ_PERSIST_FILE_PATH, buf, sizeof(buf), &len) == ESP_OK && len == sizeof(r) + 4u, "the file is rev + record");
    buf[4 + AZ_PERSIST_HDR_LEN + 8] ^= 0x40u;
    TEST_CHECK(cfg_fs_write_atomic(AZ_PERSIST_FILE_PATH, buf, len) == ESP_OK, "rewrite damaged");
    TEST_CHECK(autotune_az_persist_read(&got) == AZP_READ_OK && !az_persist_valid(&got, sizeof(got)), "the damaged file reads but its CRC fails");
    TEST_CHECK(cfg_fs_write_atomic(AZ_PERSIST_FILE_PATH, buf, len - 10u) == ESP_OK && autotune_az_persist_read(&got) == AZP_READ_BAD, "a truncated file is not read as a record");
}

static void test_store_generation(void)
{
    TEST_SECTION("store: a write built before an erase or a kiln reset is dropped (generation); an erase for reset removes the file");
    mount_fresh();
    az_persist_rec_t r, got;
    fill(&r);
    const uint32_t g0 = autotune_az_persist_gen();
    TEST_CHECK(autotune_az_persist_erase() && autotune_az_persist_gen() != g0, "an erase bumps the generation");
    TEST_CHECK(autotune_az_persist_write(&r, g0) && !file_exists(), "B-L1: a write carrying the old generation creates nothing");
    TEST_CHECK(autotune_az_persist_write(&r, autotune_az_persist_gen()) && file_exists(), "a write carrying the current generation lands");
    const uint32_t g1 = autotune_az_persist_gen();
    TEST_CHECK(autotune_az_persist_erase_for_reset() == ESP_OK && !file_exists() && autotune_az_persist_gen() != g1, "B-L5: the kiln reset's erase bumps the generation and removes the file");
    TEST_CHECK(autotune_az_persist_erase_for_reset() == ESP_ERR_NOT_FOUND, "B-L5: a reset with nothing stored reports not found (counted as absent)");
    TEST_CHECK(autotune_az_persist_write(&r, g1) && !file_exists(), "B-L5: a save queued before the reset cannot recreate the file");
    (void)got;
}

int main(void)
{
    test_store_generation();
    test_record_header();
    test_store_roundtrip();
    test_store_damage();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
