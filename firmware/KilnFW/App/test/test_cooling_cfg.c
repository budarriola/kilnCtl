// Host tests for persist/cooling_cfg.c: the safe opening temperature (default 200 F, 100..300 F, saved only on change) and the stored
// model (once), over a real cfg_fs scratch dir. COOLING package, owner 2026-12-26.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define TCC_PID() ((unsigned long)GetCurrentProcessId())
#define TCC_MKDIR(p) _mkdir(p)
#define TCC_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define TCC_PID() ((unsigned long)getpid())
#define TCC_MKDIR(p) mkdir((p), 0755)
#define TCC_RMDIR(p) rmdir(p)
#endif

#include <math.h>
#include "test_common.h"

#include "cfg_fs.h"
#include "esp_err.h"
#include "fake_kv.h"
#include "pref_cfg_fs.h"

#include "../drivers/persist/cooling_cfg.h"

static char TCC_BASE_BUF[64];
static const char *TCC_BASE = TCC_BASE_BUF; /* "cfg_fs_test_cooling_cfg_<process id>": two runs in one folder never share it */
static void tcc_base_init(void)
{
    snprintf(TCC_BASE_BUF, sizeof(TCC_BASE_BUF), "cfg_fs_test_cooling_cfg_%lu", TCC_PID());
}

static unsigned s_tl_listened = 0, s_tl_last = 0;
static void tl_listener(uint8_t h) { s_tl_listened++; s_tl_last = h; }

static int count_files_written(void)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", TCC_BASE, COOLING_CFG_FILE_PATH);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

/* a missing file is fine; any other failure to remove (a held file) is a failed SETUP, reported as one, with the OS error */
static void tcc_remove_checked(const char *path)
{
    if (remove(path) != 0 && errno != ENOENT) {
        printf("  setup: remove(%s) failed, errno %d (%s)\n", path, errno, strerror(errno));
        TEST_CHECK(false, "setup: a scratch file could not be removed");
    }
}

static void tcc_mount(bool wipe)
{
    char path[600];
    if (wipe) {
        snprintf(path, sizeof(path), "%s/.tmp/%s", TCC_BASE, COOLING_CFG_FILE_PATH);
        tcc_remove_checked(path);
        snprintf(path, sizeof(path), "%s/%s", TCC_BASE, COOLING_CFG_FILE_PATH);
        tcc_remove_checked(path);
        snprintf(path, sizeof(path), "%s/.tmp", TCC_BASE);
        TCC_RMDIR(path);
        TCC_RMDIR(TCC_BASE);
    }
    TEST_CHECK(TCC_MKDIR(TCC_BASE) == 0 || errno == EEXIST, "setup: the scratch dir is created");
    cfg_fs_deinit();
    pref_cfg_fs_reset_write_fn_for_test();
    fake_kv_reset_all();
    TEST_CHECK(cfg_fs_init(TCC_BASE, NULL) == ESP_OK, "cfg_fs mounts against the scratch dir");
    cooling_cfg_reset_for_test();
}

void run_test_cooling_cfg(void)
{
    tcc_base_init();
    TEST_SECTION("cooling_cfg -- default, range, save only on change, survives a restart, bad file");
    tcc_mount(true);
    TEST_CHECK(cooling_cfg_safe_open_dc() == COOLING_SAFE_OPEN_DEFAULT_DC, "before start: the default, 200 F");
    TEST_CHECK(cooling_cfg_start() == ESP_OK, "start with no file");
    TEST_CHECK(cooling_cfg_safe_open_dc() == 933, "default 93.3 C = 200 F");
    cooling_model_t m;
    TEST_CHECK(!cooling_cfg_get_model(&m), "no model before the first complete cooldown");

    TEST_CHECK(cooling_cfg_set_safe_open_dc(COOLING_SAFE_OPEN_MIN_DC - 1) == ESP_ERR_INVALID_ARG, "below 100 F refused");
    TEST_CHECK(cooling_cfg_set_safe_open_dc(COOLING_SAFE_OPEN_MAX_DC + 1) == ESP_ERR_INVALID_ARG, "above 300 F refused");
    TEST_CHECK(cooling_cfg_safe_open_dc() == 933, "a refused value changes nothing");
    TEST_CHECK(count_files_written() == 0, "an unchanged value and refused values write no file");
    TEST_CHECK(cooling_cfg_set_safe_open_dc(933) == ESP_OK, "the same value is OK");
    TEST_CHECK(count_files_written() == 0, "the same value writes nothing (saved only on change)");
    const uint32_t g0 = cooling_cfg_generation();
    TEST_CHECK(cooling_cfg_set_safe_open_dc(COOLING_SAFE_OPEN_MIN_DC) == ESP_OK && cooling_cfg_safe_open_dc() == 378, "100 F accepted");
    TEST_CHECK(cooling_cfg_generation() == g0 + 1u && count_files_written() == 1, "a change writes the file once and bumps the generation");
    TEST_CHECK(cooling_cfg_set_safe_open_dc(COOLING_SAFE_OPEN_MAX_DC) == ESP_OK && cooling_cfg_safe_open_dc() == 1489, "300 F accepted");
    TEST_CHECK(cooling_cfg_set_safe_open_dc(1000) == ESP_OK, "100 C accepted");

    cooling_model_t in = {0.15f, 0.0001f, COOLING_SRC_MEASURED};
    TEST_CHECK(cooling_cfg_set_model(&in) == ESP_OK && cooling_cfg_get_model(&m) && m.src == COOLING_SRC_MEASURED, "model stored");
    const uint32_t g1 = cooling_cfg_generation();
    TEST_CHECK(cooling_cfg_set_model(&in) == ESP_OK && cooling_cfg_generation() == g1, "the same model is not written again");
    cooling_model_t bad = {5.0f, 0.0f, COOLING_SRC_MEASURED};
    TEST_CHECK(cooling_cfg_set_model(&bad) == ESP_ERR_INVALID_ARG, "an impossible model is refused");

    /* restart */
    cooling_cfg_reset_for_test();
    TEST_CHECK(cooling_cfg_start() == ESP_OK, "restart: start reads the file");
    TEST_CHECK(cooling_cfg_safe_open_dc() == 1000, "the saved safe temperature survives a restart");
    TEST_CHECK(cooling_cfg_get_model(&m) && fabsf(m.a_per_h - 0.15f) < 1e-6f, "the model survives a restart");

    /* TIMELIMIT (owner 2026-12-31): the longest firing, whole hours 1..168, default 36, in the same record */
    TEST_CHECK(cooling_cfg_firing_limit_h() == 36, "TIMELIMIT: a record from before the setting reads as the default, 36 h");
    {
        const uint32_t g = cooling_cfg_generation();
        TEST_CHECK(cooling_cfg_set_firing_limit_h(0) == ESP_ERR_INVALID_ARG && cooling_cfg_set_firing_limit_h(169) == ESP_ERR_INVALID_ARG && cooling_cfg_firing_limit_h() == 36,
                   "TIMELIMIT: 0 and 169 h are refused, nothing changes");
        TEST_CHECK(cooling_cfg_set_firing_limit_h(36) == ESP_OK && cooling_cfg_generation() == g, "TIMELIMIT: the default value again writes nothing");
        cooling_cfg_set_limit_listener(tl_listener);
        TEST_CHECK(cooling_cfg_set_firing_limit_h(168) == ESP_OK && cooling_cfg_firing_limit_h() == 168 && cooling_cfg_generation() == g + 1u, "TIMELIMIT: 168 h accepted and written once");
        TEST_CHECK(s_tl_listened == 1u && s_tl_last == 168u, "TIMELIMIT: the executor's copy is told at once");
        TEST_CHECK(cooling_cfg_set_firing_limit_h(168) == ESP_OK && cooling_cfg_generation() == g + 1u && s_tl_last == 168u, "TIMELIMIT: an unchanged value writes nothing (the executor's copy is set again, harmlessly)");
        TEST_CHECK(cooling_cfg_set_firing_limit_h(1) == ESP_OK && cooling_cfg_firing_limit_h() == 1, "TIMELIMIT: 1 h accepted");
        TEST_CHECK(cooling_cfg_set_firing_limit_h(48) == ESP_OK && cooling_cfg_safe_open_dc() == 1000 && cooling_cfg_get_model(&m), "TIMELIMIT: the safe temperature and the model are kept");
        cooling_cfg_reset_for_test(); /* a restart */
        cooling_cfg_set_limit_listener(tl_listener);
        s_tl_listened = 0;
        TEST_CHECK(cooling_cfg_start() == ESP_OK && cooling_cfg_firing_limit_h() == 48 && cooling_cfg_safe_open_dc() == 1000 && cooling_cfg_get_model(&m), "TIMELIMIT: the limit survives a restart with the rest of the record");
        TEST_CHECK(s_tl_listened == 1u && s_tl_last == 48u, "TIMELIMIT: start hands the stored limit to the executor's copy");
        uint8_t h = 0;
        TEST_CHECK(cooling_cfg_parse_firing_limit_h("36", &h) && h == 36 && cooling_cfg_parse_firing_limit_h("1", &h) && h == 1 && cooling_cfg_parse_firing_limit_h("168", &h) && h == 168, "TIMELIMIT parse: whole hours 1..168");
        h = 7;
        TEST_CHECK(!cooling_cfg_parse_firing_limit_h("0", &h) && !cooling_cfg_parse_firing_limit_h("169", &h) && !cooling_cfg_parse_firing_limit_h("-5", &h) && !cooling_cfg_parse_firing_limit_h("36.5", &h) &&
                       !cooling_cfg_parse_firing_limit_h("36h", &h) && !cooling_cfg_parse_firing_limit_h("", &h) && !cooling_cfg_parse_firing_limit_h(NULL, &h) && !cooling_cfg_parse_firing_limit_h("300", &h) && h == 7,
                   "TIMELIMIT parse: anything but a whole number in range is refused, output untouched");
    }

    /* validator */
    uint8_t blob[COOLING_CFG_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    blob[0] = 1;
    blob[2] = (uint8_t)(933 & 0xff);
    blob[3] = (uint8_t)(933 >> 8);
    TEST_CHECK(cooling_cfg_file_validate(blob, sizeof(blob)), "validator: a good record");
    TEST_CHECK(!cooling_cfg_file_validate(blob, sizeof(blob) - 1), "validator: wrong size");
    blob[3] = 0x7f;
    TEST_CHECK(!cooling_cfg_file_validate(blob, sizeof(blob)), "validator: safe temperature out of range");
    blob[3] = (uint8_t)(933 >> 8);
    blob[12] = 168;
    TEST_CHECK(cooling_cfg_file_validate(blob, sizeof(blob)), "TIMELIMIT validator: 168 h is a good record");
    blob[12] = 169;
    TEST_CHECK(!cooling_cfg_file_validate(blob, sizeof(blob)), "TIMELIMIT validator: 169 h is not");
    blob[12] = 0;
    blob[0] = 9;
    TEST_CHECK(!cooling_cfg_file_validate(blob, sizeof(blob)), "validator: unknown version");
    blob[0] = 1;
    blob[1] = 2; /* model flag with a zero model */
    TEST_CHECK(!cooling_cfg_file_validate(blob, sizeof(blob)), "validator: a model flag with an impossible model");

    /* a rejected file: defaults and saves refused */
    tcc_mount(true);
    {
        char path[600];
        snprintf(path, sizeof(path), "%s/%s", TCC_BASE, COOLING_CFG_FILE_PATH);
        FILE *f = fopen(path, "wb");
        TEST_CHECK(f != NULL, "setup: the garbage file is created");
        if (f) { TEST_CHECK(fwrite("garbage-garbage-garbage", 1, 23, f) == 23, "setup: the garbage file is written"); fclose(f); }
    }
    cooling_cfg_reset_for_test();
    cooling_cfg_start();
    TEST_CHECK(cooling_cfg_safe_open_dc() == 933, "a rejected file: the default stands");
    TEST_CHECK(cooling_cfg_set_safe_open_dc(1000) != ESP_OK, "a rejected file: saves are refused until it is discarded");

    /* the settings route's text -> tenths of a degree C (settings_http.c uses this one function) */
    {
        int16_t v = 0;
        TEST_CHECK(cooling_cfg_parse_safe_open_c("93.3", &v) && v == 933, "parse: 93.3 C is 933");
        TEST_CHECK(cooling_cfg_parse_safe_open_c("37.8", &v) && v == 378, "parse: 100 F (37.8 C) is the lower edge");
        TEST_CHECK(cooling_cfg_parse_safe_open_c("148.9", &v) && v == 1489, "parse: 300 F (148.9 C) is the upper edge");
        TEST_CHECK(cooling_cfg_parse_safe_open_c("37.75", &v) && v == 378, "parse: a hair under the edge is the edge (page rounding)");
        v = 555;
        TEST_CHECK(!cooling_cfg_parse_safe_open_c("37.6", &v) && v == 555, "parse: below 100 F refused, output untouched");
        TEST_CHECK(!cooling_cfg_parse_safe_open_c("149.1", &v) && v == 555, "parse: above 300 F refused");
        TEST_CHECK(!cooling_cfg_parse_safe_open_c("", &v) && !cooling_cfg_parse_safe_open_c(NULL, &v), "parse: empty and NULL refused");
        TEST_CHECK(!cooling_cfg_parse_safe_open_c("93.3x", &v) && !cooling_cfg_parse_safe_open_c("abc", &v) && !cooling_cfg_parse_safe_open_c("nan", &v) &&
                       !cooling_cfg_parse_safe_open_c("inf", &v),
                   "parse: text that is not exactly a finite number refused");
        TEST_CHECK(!cooling_cfg_parse_safe_open_c("-93.3", &v) && !cooling_cfg_parse_safe_open_c("0", &v), "parse: zero and negative refused");
    }

    /* L1: a model save and a settings save must not lose each other. A concurrent overlap cannot be staged on the host, so the ORDER is pinned in
     * the source: the change is applied to the CURRENT state after the save lock is taken (a copy taken before it could revert the user's
     * temperature), and the setters touch no state of their own. */
    {
        char *path = test_resolve_from_here(__FILE__, "../drivers/persist/cooling_cfg.c");
        FILE *f = path ? fopen(path, "rb") : NULL;
        char *src = (char *)calloc(1, 65536);
        size_t n = (f && src) ? fread(src, 1, 65535, f) : 0;
        if (f) fclose(f);
        free(path);
        TEST_CHECK(n > 0, "L1: could read cooling_cfg.c");
        const char *fn = src ? strstr(src, "static esp_err_t commit_change(") : NULL;
        const char *take = fn ? strstr(fn, "cfg_save_lock_take(&s_save);") : NULL;
        const char *copy = fn ? strstr(fn, "cooling_cfg_state_t next = s_state;") : NULL;
        TEST_CHECK(take != NULL && copy != NULL && take < copy, "L1: MUST GO RED if the state copy moves in front of the save lock (the copy is taken INSIDE the lock)");
        const char *sdc = src ? strstr(src, "esp_err_t cooling_cfg_set_safe_open_dc(") : NULL;
        const char *sm = src ? strstr(src, "esp_err_t cooling_cfg_set_model(") : NULL;
        const char *sdc_end = sdc ? strstr(sdc, "\n}") : NULL;
        const char *sm_end = sm ? strstr(sm, "\n}") : NULL;
        bool setter_copies = false;
        for (const char *q = sdc; q && sdc_end && (q = strstr(q, "s_state")) != NULL && q < sdc_end; q++) setter_copies = true;
        for (const char *q = sm; q && sm_end && (q = strstr(q, "s_state")) != NULL && q < sm_end; q++) setter_copies = true;
        TEST_CHECK(sdc && sm && !setter_copies, "L1: the setters read no state of their own before the lock (no equality test outside it either)");
        free(src);
        /* the model save keeps the user's temperature and the other way round */
        tcc_mount(true);
        cooling_cfg_start();
        cooling_model_t m;
        cooling_model_default(&m);
        m.src = COOLING_SRC_MEASURED;
        TEST_CHECK(cooling_cfg_set_safe_open_dc(1200) == ESP_OK && cooling_cfg_set_model(&m) == ESP_OK && cooling_cfg_safe_open_dc() == 1200, "L1: a model save keeps the user's temperature");
        m.a_per_h *= 1.5f; m.b_per_h_c *= 1.5f;
        TEST_CHECK(cooling_cfg_set_safe_open_dc(1300) == ESP_OK && cooling_cfg_set_model(&m) == ESP_OK && cooling_cfg_safe_open_dc() == 1300, "L1: and again after a second change");
        cooling_model_t got;
        TEST_CHECK(cooling_cfg_get_model(&got) && fabsf(got.a_per_h - m.a_per_h) < 1e-4f, "L1: the model getter returns what was saved");
    }
    cfg_fs_deinit();
    { /* the pid-named scratch folder is this run's own: remove it */
        char path[600];
        snprintf(path, sizeof(path), "%s/.tmp/%s", TCC_BASE, COOLING_CFG_FILE_PATH); (void)remove(path);
        snprintf(path, sizeof(path), "%s/%s", TCC_BASE, COOLING_CFG_FILE_PATH); (void)remove(path);
        snprintf(path, sizeof(path), "%s/.tmp", TCC_BASE); (void)TCC_RMDIR(path);
        (void)TCC_RMDIR(TCC_BASE);
    }
}
