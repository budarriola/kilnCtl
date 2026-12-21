// Golden for tools/PcTools/src/kilnctrl/config_convert.py's zones_blob store.
//
// config_convert.py hand-mirrors zones_cfg_t's byte layout as Python
// struct format strings. A total-size check (896) cannot catch a field
// reorder, a float<->int32 type change, or a padding shift that keeps the
// total size, and any of those would make the Python decoder read garbage.
// This test closes that gap from the FIRMWARE side:
//
//   1. Fill every field of a zones_cfg_t with a distinct per-field sentinel,
//      assigned through the field's REAL C type (so a float->int32 change
//      truncates the value and changes the bytes).
//   2. Save it through the REAL nvs_save() (zones_config_store.c, #included
//      by test_zones_http.c in this same executable) -- the actual write path,
//      including its zones_config_json_compute_crc() stamp -- and read the
//      exact bytes back out of the fake NVS.
//   3. Emit a text golden: the blob as hex, plus one line per field giving
//      its path, byte offset, size and intended value.
//   4. Compare against the committed golden,
//      tools/PcTools/tests/fixtures/config_convert/zones_cfg_golden.txt.
//
// tools/PcTools/tests/test_config_convert_zones_golden.py decodes that same
// committed file with config_convert.py and checks every field value, so
// a layout change on either side goes red: a C-side change fails this test
// (the regenerated text differs from the committed file); a Python-side
// change fails the pytest (decoded values differ from the field lines).
//
// Regenerate after an intentional zones_cfg_t change by running the zones
// host-test executable with KILNCTL_REGEN_CONFIG_CONVERT_GOLDENS=1 set, then
// update config_convert.py until the pytest passes again.
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"

#ifdef _MSC_VER
/* ZBG_U assigns an unsigned long sentinel through each field's real type on
 * purpose (every sentinel fits its field); C4244 on that is expected. */
#pragma warning(disable : 4244)
#endif

#include "esp_err.h"
#include "esp_crc.h"
#include "fake_kv.h"
#include "hal_kv.h"

#ifdef _WIN32
#include <direct.h>
#define ZBG_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define ZBG_MKDIR(p) mkdir((p), 0755)
#endif
#include "cfg_fs.h"
#include "zones_config_cfg_fs.h"
#include "zones_http_internal.h" /* s_zones, nvs_save(), NVS_NAMESPACE/NVS_KEY_ZONES */

#define ZBG_GOLDEN_REL "../../../../tools/PcTools/tests/fixtures/config_convert/zones_cfg_golden.txt"
#define ZBG_REGEN_ENV "KILNCTL_REGEN_CONFIG_CONVERT_GOLDENS"

/* Padding bytes natural C alignment puts in zones_cfg_t today: 2 after the
 * 6-byte header, 8 per zone_cfg_t (3+3+2; the old 2-byte hole before
 * hyst_c became tc_sheath_tau_s in v27, one byte of the hole after relay_type
 * became model_source in v28; v29 appends the loss model, ending in one byte, so the element gains 3 tail padding bytes = 11), 3 after timing_profile_count.
 * A field added to the struct but not to the fill below would show up as
 * extra "padding" here, so this is also the "every field was set" check. */
#define ZBG_EXPECTED_PAD_BYTES (11u * MAX31856_CHANNEL_COUNT + 3u)

static char s_text[64 * 1024];
static size_t s_text_len;
static uint8_t s_covered[sizeof(zones_cfg_t)];
static int s_f_next;
static unsigned s_u8_next;
static unsigned s_u16_next;

static void zbg_emit(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(s_text + s_text_len, sizeof(s_text) - s_text_len, fmt, ap);
    va_end(ap);
    if (w > 0 && (size_t)w < sizeof(s_text) - s_text_len) {
        s_text_len += (size_t)w;
    }
}

static size_t zbg_mark(const zones_cfg_t *c, const void *field, size_t size)
{
    size_t off = (size_t)((const uint8_t *)field - (const uint8_t *)c);
    for (size_t i = 0; i < size && off + i < sizeof(s_covered); i++) {
        if (s_covered[off + i]) {
            TEST_CHECK(false, "zones blob golden: a field was filled twice (overlapping byte range)");
        }
        s_covered[off + i] = 1;
    }
    return off;
}

/* Exact in binary32, never an integer, alternating sign: reinterpreting one
 * of these as any integer type (or vice versa) cannot round-trip. */
static float zbg_next_f(void)
{
    s_f_next++;
    float v = (float)(s_f_next * 8 + 1) + 0.25f;
    return (s_f_next & 1) ? -v : v;
}

static unsigned zbg_next_u8(void)
{
    return s_u8_next++;
}

static unsigned zbg_next_u16(void)
{
    unsigned v = s_u16_next;
    s_u16_next += 0x0101u;
    return v;
}

static void zbg_line(const char *kind, const char *prefix, int idx, const char *name, size_t off, size_t size)
{
    if (prefix) {
        zbg_emit("%s %s[%d].%s %u %u ", kind, prefix, idx, name, (unsigned)off, (unsigned)size);
    } else {
        zbg_emit("%s %s %u %u ", kind, name, (unsigned)off, (unsigned)size);
    }
}

/* Every assignment goes through the field's real declared type. */
#define ZBG_F(pfx, idx, lval, name)                                                                   \
    do {                                                                                               \
        float v_ = zbg_next_f();                                                                       \
        (lval) = v_;                                                                                   \
        zbg_line("f", pfx, idx, name, zbg_mark(c, &(lval), sizeof(lval)), sizeof(lval));               \
        zbg_emit("%.2f\n", (double)v_);                                                                \
    } while (0)
#define ZBG_U(pfx, idx, lval, name, value)                                                            \
    do {                                                                                               \
        unsigned long v_ = (unsigned long)(value);                                                     \
        (lval) = v_;                                                                                   \
        zbg_line("u", pfx, idx, name, zbg_mark(c, &(lval), sizeof(lval)), sizeof(lval));               \
        zbg_emit("%lu\n", v_);                                                                         \
    } while (0)
#define ZBG_S(pfx, idx, arr, name, text)                                                              \
    do {                                                                                               \
        memset((arr), 0, sizeof(arr));                                                                 \
        memcpy((arr), (text), strlen(text));                                                           \
        zbg_line("s", pfx, idx, name, zbg_mark(c, (arr), sizeof(arr)), sizeof(arr));                   \
        zbg_emit("\"%s\"\n", (text));                                                                  \
    } while (0)

#define ZF(m) ZBG_F("zones", zi, z->m, #m)
#define ZB(m) ZBG_U("zones", zi, z->m, #m, zbg_next_u8())
#define ZH(m) ZBG_U("zones", zi, z->m, #m, zbg_next_u16())

static void zbg_fill_zone(zones_cfg_t *c, int zi)
{
    static const char *const names[MAX31856_CHANNEL_COUNT] = {"ABCDEFGHIJKLMNO", "z1", "Zone_2-x"};
    zone_cfg_t *z = &c->zones[zi];
    ZBG_S("zones", zi, z->name, "name", names[zi]);
    ZF(cal_offset_c);
    ZF(pid_kp);
    ZF(pid_ki);
    ZF(pid_kd);
    ZF(max_ramp_c_per_hr);
    ZF(sanity_rate_c_per_min);
    ZF(max_temp_c);
    ZF(min_temp_c);
    ZF(heater_window_ms);
    ZF(heater_min_on_ms);
    ZF(heater_min_off_ms);
    ZF(guard_wrong_dir_window_s);
    ZF(guard_wrong_dir_rate_c_per_min);
    ZF(guard_off_settle_s);
    ZF(guard_runaway_rate_c_per_min);
    ZF(guard_runaway_margin_c);
    ZF(guard_drift_period_s);
    ZF(guard_sensor_fault_debounce_ticks);
    ZF(guard_frozen_window_s);
    ZF(cross_zone_max_delta_c);
    ZF(model_k_dc);
    ZF(model_tau_s);
    ZF(model_dead_time_s);
    ZF(fuzzy_strength_pct);
    ZF(coupling_coeff[0]);
    ZF(coupling_coeff[1]);
    ZF(coupling_coeff[2]);
    ZF(coupling_tau_s[0]);
    ZF(coupling_tau_s[1]);
    ZF(coupling_tau_s[2]);
    ZF(coupling_dead_time_s[0]);
    ZF(coupling_dead_time_s[1]);
    ZF(coupling_dead_time_s[2]);
    ZB(relay_mask);
    ZB(control_mode);
    ZB(tc_type);
    ZB(thermo_mask);
    ZB(ct_mask);
    ZB(timing_profile);
    ZB(settings_source[0]);
    ZB(settings_source[1]);
    ZB(settings_source[2]);
    ZB(settings_source[3]);
    ZB(settings_source[4]);
    ZB(tuning_valid);
    ZB(tuning_method);
    ZB(tuning_rule);
    ZB(tuning_settled);
    ZB(tuning_extrapolation_converged);
    ZB(tuning_tau_consistent);
    ZF(tuning_baseline_c);
    ZF(tuning_step_ambient_c);
    ZF(tuning_raw_rise_c);
    ZF(tuning_rise_inf_c);
    ZBG_U("zones", zi, z->tuning_seq, "tuning_seq", 0xA1B2C3D0ul + (unsigned long)zi);
    ZB(adaptive_tune_enabled);
    ZF(coupling_diag_k_dc);
    ZF(ease_off_window_mult);
    ZF(approach_rate_cap_c_per_hr);
    ZF(error_band_c);
    ZF(rate_band_c_per_s);
    ZB(relay_type);
    ZB(model_source);
    ZF(progress_band_c);
    ZB(zone_type);
    ZB(failsafe_state);
    ZH(tc_sheath_tau_s);
    ZF(hyst_c);
    ZH(min_on_s);
    ZH(min_off_s);
    ZF(model_fit_temp_c);
    ZF(model_fit_ambient_c);
    ZF(coil_power_w);
    ZF(autotune_baseline_k_dc);
    ZF(loss_alpha);
    ZF(loss_beta);
    ZF(loss_t_amb_c);
    ZF(loss_t_lo_c);
    ZF(loss_t_hi_c);
    ZB(loss_source);
}

#define TF(m) ZBG_F("timing_profiles", ti, t->m, #m)

static void zbg_fill_timing_profile(zones_cfg_t *c, int ti)
{
    static const char *const names[MAX31856_CHANNEL_COUNT] = {"TPabcde", "t1", ""};
    zone_timing_profile_t *t = &c->timing_profiles[ti];
    ZBG_S("timing_profiles", ti, t->name, "name", names[ti]);
    TF(guard_progress_duty_min);
    TF(guard_progress_window_s);
    TF(guard_drift_hysteresis_c);
    TF(guard_frozen_eps_c);
    TF(guard_cross_zone_period_s);
    TF(bangbang_hysteresis_c);
    TF(cooling_limited_margin_c);
    TF(cooling_limited_hold_s);
    TF(ramp_lock_band_c);
}

#define HB(m, value) ZBG_U(NULL, 0, c->m, #m, (value))

static void zbg_fill(zones_cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    memset(s_covered, 0, sizeof(s_covered));
    s_f_next = 0;
    s_u8_next = 0x11u;
    s_u16_next = 0x1234u;

    HB(version, ZONES_CFG_VERSION); /* nvs_save() stamps this anyway */
    HB(thermo_count, zbg_next_u8());
    HB(relay_count, zbg_next_u8());
    HB(max_simultaneous_relays, zbg_next_u8());
    HB(continue_on_zone_trip, zbg_next_u8());
    HB(safety_tc_type, zbg_next_u8());
    HB(kiln_volume_dl, zbg_next_u16());
    for (int zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        zbg_fill_zone(c, zi);
    }
    HB(timing_profile_count, zbg_next_u8());
    for (int ti = 0; ti < MAX31856_CHANNEL_COUNT; ti++) {
        zbg_fill_timing_profile(c, ti);
    }
    ZBG_F(NULL, 0, c->pc_link_abort_silence_ms, "pc_link_abort_silence_ms");
    (void)zbg_mark(c, &c->crc32, sizeof(c->crc32)); /* stamped by nvs_save(), reported separately */
}

/* Compare ignoring '\r' so a CRLF checkout (core.autocrlf=true) still matches. */
static int zbg_text_equal_ignoring_cr(const char *a, const char *b, int *first_diff_line)
{
    int line = 1;
    while (*a || *b) {
        if (*a == '\r') {
            a++;
            continue;
        }
        if (*b == '\r') {
            b++;
            continue;
        }
        if (*a != *b) {
            *first_diff_line = line;
            return 0;
        }
        if (*a == '\n') {
            line++;
        }
        a++;
        b++;
    }
    return 1;
}

static void test_zones_blob_golden_matches_firmware_layout(void)
{
    TEST_SECTION("zones_cfg_t golden for config_convert.py -- real nvs_save() bytes, every field distinct");

    cfg_fs_deinit();
    zones_config_load_fault_reset_for_test(); /* clears the cannot-decide save gate an earlier test in this exe may leave */
    zones_config_cfg_fs_reset_write_fn_for_test();
    fake_kv_reset_all();
    hal_kv_init_partition(KILN_NVS_PARTITION);
    /* Saves go to the cfg file only (NVS dual-write closed): mount a scratch
     * directory and start from no zones file. */
    (void)ZBG_MKDIR("cfg_fs_test_zones_golden");
    TEST_CHECK(cfg_fs_init("cfg_fs_test_zones_golden", NULL) == ESP_OK, "zones blob golden: cfg_fs mounts");
    (void)cfg_fs_delete(ZONES_CFG_FILE_PATH);

    s_text_len = 0;
    s_text[0] = '\0';
    zones_cfg_t *c = &s_zones.cfg;
    zbg_emit("# zones_cfg_t golden -- GENERATED by firmware/KilnFW/App/test/test_zones_blob_golden.c.\n");
    zbg_emit("# Do not edit by hand; regenerate with %s=1 (see that file's header).\n", ZBG_REGEN_ENV);
    zbg_emit("# Field lines: <f|u|s> <path> <offset> <size> <value>\n");
    zbg_fill(c);

    size_t uncovered = 0;
    for (size_t i = 0; i < sizeof(s_covered); i++) {
        uncovered += s_covered[i] ? 0u : 1u;
    }
    TEST_CHECK(uncovered == ZBG_EXPECTED_PAD_BYTES,
               "zones blob golden: every zones_cfg_t field is filled (only alignment padding left over) -- "
               "a new field needs a line in zbg_fill_zone()/zbg_fill()");

    TEST_CHECK(nvs_save() == ESP_OK, "zones blob golden: real nvs_save() succeeds");

    uint8_t blob[sizeof(zones_cfg_t)];
    static uint8_t filebuf[4 + sizeof(zones_cfg_t)];
    size_t len = 0;
    bool read_ok = cfg_fs_read(ZONES_CFG_FILE_PATH, filebuf, sizeof(filebuf), &len) == ESP_OK;
    if (read_ok && len >= 4) {
        len -= 4; /* 4-byte LE rev prefix */
        memcpy(blob, filebuf + 4, len < sizeof(blob) ? len : sizeof(blob));
    } else {
        read_ok = false;
    }
    TEST_CHECK(read_ok && len == sizeof(zones_cfg_t), "zones blob golden: blob reads back from the cfg file at full size");
    if (!read_ok || len != sizeof(zones_cfg_t)) {
        return;
    }

    for (size_t i = 0; i < sizeof(s_covered); i++) {
        if (!s_covered[i] && blob[i] != 0) {
            TEST_CHECK(false, "zones blob golden: a padding byte is non-zero in the saved blob");
            break;
        }
    }

    /* Not zones_config_json_decode_blob(): its trailing
     * zones_config_json_validate() rightly refuses these out-of-range
     * sentinels, and raise_heater_timing_to_floors() rewrites fields. What
     * the golden needs is narrower: nvs_save() writes the struct's own bytes
     * verbatim (CRC stamped in place), which this pins directly. The CRC
     * itself is checked independently on the Python side (zlib.crc32 over
     * the blob with the crc32 field zeroed). */
    TEST_CHECK(memcmp(blob, &s_zones.cfg, sizeof(zones_cfg_t)) == 0,
               "zones blob golden: nvs_save() wrote the in-RAM struct byte for byte");
    TEST_CHECK(s_zones.cfg.crc32 == zones_config_json_compute_crc(&s_zones.cfg),
               "zones blob golden: nvs_save() stamped the firmware CRC");

    /* Pin the host stub of esp_crc32_le() (test/stubs/esp_crc.h, a C bit-loop, NOT the on-target ROM
     * routine) to the standard CRC-32/ISO-HDLC check value, so the Python-side
     * test_config_convert_zones_golden.py CRC assertion rests on a CRC the firmware code path
     * demonstrably computes as plain CRC-32. */
    {
        static const uint8_t check[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
        TEST_CHECK(esp_crc32_le(0, check, 9) == 0xCBF43926u,
                   "zones blob golden: esp_crc32_le(\"123456789\") is the standard CRC-32 check value");
    }

    zbg_emit("version %u\n", (unsigned)ZONES_CFG_VERSION);
    zbg_emit("sizeof zones_cfg_t %u\n", (unsigned)sizeof(zones_cfg_t));
    zbg_emit("sizeof zone_cfg_t %u\n", (unsigned)sizeof(zone_cfg_t));
    zbg_emit("sizeof zone_timing_profile_t %u\n", (unsigned)sizeof(zone_timing_profile_t));
    zbg_emit("pad_bytes %u\n", (unsigned)uncovered);
    zbg_emit("crc32 %u 0x%08lx\n", (unsigned)offsetof(zones_cfg_t, crc32), (unsigned long)s_zones.cfg.crc32);
    zbg_emit("blob ");
    for (size_t i = 0; i < len; i++) {
        zbg_emit("%02x", blob[i]);
    }
    zbg_emit("\n");

    char *golden_path = test_resolve_from_here(__FILE__, ZBG_GOLDEN_REL);
    TEST_CHECK(golden_path != NULL, "zones blob golden: resolve golden path");
    if (!golden_path) {
        return;
    }
    const char *regen = getenv(ZBG_REGEN_ENV);
    if (regen && regen[0] == '1') {
        FILE *f = fopen(golden_path, "wb");
        TEST_CHECK(f != NULL, "zones blob golden: open golden for regeneration");
        if (f) {
            fwrite(s_text, 1, s_text_len, f);
            fclose(f);
            printf("  regenerated %s\n", golden_path);
        }
    }
    char *committed = test_read_whole_file(golden_path);
    if (!committed) {
        printf("  golden not found at %s\n", golden_path);
        TEST_CHECK(false, "zones blob golden: committed golden file exists");
    } else {
        int diff_line = 0;
        int same = zbg_text_equal_ignoring_cr(s_text, committed, &diff_line);
        if (!same) {
            printf("  zones_cfg_t golden differs from the committed file at line %d: %s\n"
                   "  zones_cfg_t's layout (or this test's fill) changed. If intentional, regenerate with\n"
                   "  %s=1 and update tools/PcTools/src/kilnctrl/config_convert.py to match.\n",
                   diff_line, golden_path, ZBG_REGEN_ENV);
        }
        TEST_CHECK(same, "zones blob golden: firmware-generated golden matches the committed file");
        free(committed);
    }
    free(golden_path);

    fake_kv_reset_all();
    memset(&s_zones.cfg, 0, sizeof(s_zones.cfg));
}

/* v26 is a tail case since the 27->28 bump (the one D1 step is v28 -> v29 since the 28->29 bump; v27 is a tail case; the v28 step is tested by
 * zones_v27.bin below); this fixture keeps proving the v26 path against a real-CRC blob.
 * Original note: the v26 -> v27 conversion was exercised against a captured v26 blob. cfg_blobs/zones_v26.bin is a
 * minimal valid v26 config (2 zones, "ZoneA", kp 3.5, max 1150 C, relay
 * mask 1, real v26 CRC) with 0x1234/0x1235/0x1236 written into each zone's
 * offset-222 bytes: on v26 those
 * two bytes per zone were padding, so this is exactly "stray, non-zero
 * padding" and the step must zero it rather than adopt it as a lag tau. */
#define ZBG_V26_FIXTURE_REL "cfg_blobs/zones_v26.bin"

static void test_zones_v26_fixture_migrates_through_the_step(void)
{
    char *path = test_resolve_from_here(__FILE__, ZBG_V26_FIXTURE_REL);
    TEST_CHECK(path != NULL, "zones v26 fixture: resolve path");
    if (!path) {
        return;
    }
    static uint8_t blob[sizeof(zones_cfg_t) + 16];
    size_t len = 0;
    FILE *f = fopen(path, "rb");
    TEST_CHECK(f != NULL, "zones v26 fixture: cfg_blobs/zones_v26.bin opens");
    if (f) {
        len = fread(blob, 1, sizeof(blob), f);
        fclose(f);
    }
    free(path);
    TEST_CHECK(len == sizeof(zones_cfg_v26_t), "zones v26 fixture: length is sizeof(zones_cfg_v26_t)");
    TEST_CHECK(blob[0] == 26, "zones v26 fixture: version byte is 26");
    if (len != sizeof(zones_cfg_v26_t)) {
        return;
    }

    static zones_cfg_t out;
    const char *reason = NULL;
    zones_decode_result_t r = zones_config_json_decode_blob(blob, len, &out, &reason);
    TEST_CHECK(r == ZONES_DECODE_OK, "zones v26 fixture: decodes (migrated through zones_cfg_step_v26_to_v27)");
    if (r != ZONES_DECODE_OK) {
        printf("  reason: %s\n", reason ? reason : "(null)");
        return;
    }
    const zones_cfg_v26_t *src = (const zones_cfg_v26_t *)blob;
    TEST_CHECK(out.version == ZONES_CFG_VERSION, "zones v26 fixture: migrated struct is current version");
    TEST_CHECK(out.thermo_count == src->thermo_count && out.relay_count == src->relay_count,
               "zones v26 fixture: wrapper counts carried");
    bool tau_zero = true;
    bool name_same = true;
    bool cal_same = true;
    for (int i = 0; i < MAX31856_CHANNEL_COUNT; i++) {
        tau_zero = tau_zero && out.zones[i].tc_sheath_tau_s == 0;
        name_same = name_same && memcmp(out.zones[i].name, src->zones[i].name, sizeof(out.zones[i].name)) == 0;
        cal_same = cal_same && out.zones[i].cal_offset_c == src->zones[i].cal_offset_c;
    }
    TEST_CHECK(tau_zero, "zones v26 fixture: stray v26 padding never becomes tc_sheath_tau_s (all zones 0)");
    TEST_CHECK(name_same && cal_same, "zones v26 fixture: zone names and cal offsets carried");
    TEST_CHECK(strcmp(out.zones[0].name, "ZoneA") == 0 && out.zones[0].relay_mask == 0x01 &&
                   out.zones[0].pid_kp == 3.5f && out.zones[0].max_temp_c == 1150.0f,
               "zones v26 fixture: zone 0 values carried");

    /* Same blob with one flipped byte: the step's own CRC gate refuses it. */
    blob[30] ^= 0x01u;
    r = zones_config_json_decode_blob(blob, len, &out, &reason);
    TEST_CHECK(r == ZONES_DECODE_CORRUPT, "zones v26 fixture: a flipped byte fails the v26 CRC gate");
    blob[30] ^= 0x01u;
}

/* docs/CONFIG_MIGRATION_CHAIN.md sec 5: v27 (a tail case since the 28->29 bump; C1 model_source backfill) against a
 * real-CRC v27 blob (cfg_blobs/zones_v27.bin, see its .md): zone 0 has an identified model, zone 1
 * none, and byte 213 of every zone (the padding model_source now occupies) is stray 0x7F. */
#define ZBG_V27_FIXTURE_REL "cfg_blobs/zones_v27.bin"

/* C3 review fix 6: the model_source backfill (field added at ZONES_CFG_VERSION 28) is gated on the LITERAL source
 * version 28, not on ZONES_CFG_VERSION - 1 (which silently widens at every bump). The behaviour at 27/28 is covered by
 * the v27/v28 fixtures above; the only thing a bump would change is the expression, so pin the source text. */
static void test_model_source_backfill_gate_is_a_literal(void)
{
    TEST_SECTION("zones migrate -- the model_source backfill gate is the literal 28");
    char *path = test_resolve_from_here(__FILE__, "../drivers/persist/zones_config_migrate.c");
    TEST_CHECK(path != NULL, "resolve zones_config_migrate.c");
    if (!path) {
        return;
    }
    FILE *f = fopen(path, "rb");
    free(path);
    TEST_CHECK(f != NULL, "open zones_config_migrate.c");
    if (!f) {
        return;
    }
    static char src[400000];
    size_t n = fread(src, 1, sizeof(src) - 1, f);
    fclose(f);
    src[n] = '\0';
    const char *anchor = strstr(src, "model_source backfill");
    TEST_CHECK(anchor != NULL, "the backfill block exists");
    const char *gate = anchor ? strstr(anchor, "if (version < ") : NULL;
    TEST_CHECK(gate != NULL && strncmp(gate, "if (version < 28) {", 19) == 0,
               "the backfill is gated on `version < 28` (literal), not a ZONES_CFG_VERSION expression");
}

static void test_zones_v27_fixture_migrates_through_the_step(void)
{
    char *path = test_resolve_from_here(__FILE__, ZBG_V27_FIXTURE_REL);
    TEST_CHECK(path != NULL, "zones v27 fixture: resolve path");
    if (!path) {
        return;
    }
    static uint8_t blob[sizeof(zones_cfg_t) + 16];
    size_t len = 0;
    FILE *f = fopen(path, "rb");
    TEST_CHECK(f != NULL, "zones v27 fixture: cfg_blobs/zones_v27.bin opens");
    if (f) {
        len = fread(blob, 1, sizeof(blob), f);
        fclose(f);
    }
    free(path);
    TEST_CHECK(len == sizeof(zones_cfg_v27_t), "zones v27 fixture: length is sizeof(zones_cfg_v27_t)");
    TEST_CHECK(blob[0] == 27, "zones v27 fixture: version byte is 27");
    if (len != sizeof(zones_cfg_v27_t)) {
        return;
    }
    TEST_CHECK(((const zones_cfg_v27_t *)blob)->zones[0].tc_sheath_tau_s == 90 && blob[8 + 213] == 0x7F,
               "zones v27 fixture: carries tau 90 and the stray model_source padding byte");

    static zones_cfg_t out;
    const char *reason = NULL;
    zones_decode_result_t r = zones_config_json_decode_blob(blob, len, &out, &reason);
    TEST_CHECK(r == ZONES_DECODE_OK, "zones v27 fixture: decodes (migrated through the v27 tail case + central model_source backfill)");
    if (r != ZONES_DECODE_OK) {
        printf("  reason: %s\n", reason ? reason : "(null)");
        return;
    }
    TEST_CHECK(out.version == ZONES_CFG_VERSION, "zones v27 fixture: migrated struct is current version");
    TEST_CHECK(out.zones[0].model_source == ZONE_MODEL_SOURCE_ISOLATED,
               "zones v27 fixture: identified model -> ISOLATED (stray 0x7F not adopted)");
    TEST_CHECK(out.zones[1].model_source == ZONE_MODEL_SOURCE_NONE,
               "zones v27 fixture: no model -> NONE (stray 0x7F not adopted)");
    TEST_CHECK(out.zones[0].tc_sheath_tau_s == 90 && out.zones[0].model_k_dc == 31.96f &&
                   strcmp(out.zones[0].name, "ZoneA") == 0 && out.zones[0].pid_kp == 3.5f,
               "zones v27 fixture: real v27 fields carried unchanged");

    blob[30] ^= 0x01u;
    r = zones_config_json_decode_blob(blob, len, &out, &reason);
    TEST_CHECK(r == ZONES_DECODE_CORRUPT, "zones v27 fixture: a flipped byte fails the v27 CRC gate");
    blob[30] ^= 0x01u;
}

/* docs/CONFIG_MIGRATION_CHAIN.md sec 5: the v28 tail case (C3 loss model, v28 -> current) against a
 * real-CRC v28 blob (cfg_blobs/zones_v28.bin, see its .md): zone 0 has an identified model with
 * model_source EFFECTIVE (a real v28 field, kept), zone 1 none. The loss model must come out as "none". */
#define ZBG_V28_FIXTURE_REL "cfg_blobs/zones_v28.bin"

static void test_zones_v28_fixture_migrates_through_the_step(void)
{
    char *path = test_resolve_from_here(__FILE__, ZBG_V28_FIXTURE_REL);
    TEST_CHECK(path != NULL, "zones v28 fixture: resolve path");
    if (!path) {
        return;
    }
    static uint8_t blob[sizeof(zones_cfg_t) + 16];
    size_t len = 0;
    FILE *f = fopen(path, "rb");
    TEST_CHECK(f != NULL, "zones v28 fixture: cfg_blobs/zones_v28.bin opens");
    if (f) {
        len = fread(blob, 1, sizeof(blob), f);
        fclose(f);
    }
    free(path);
    TEST_CHECK(len == sizeof(zones_cfg_v28_t), "zones v28 fixture: length is sizeof(zones_cfg_v28_t)");
    TEST_CHECK(blob[0] == 28, "zones v28 fixture: version byte is 28");
    if (len != sizeof(zones_cfg_v28_t)) {
        return;
    }
    TEST_CHECK(((const zones_cfg_v28_t *)blob)->zones[0].model_source == ZONE_MODEL_SOURCE_EFFECTIVE,
               "zones v28 fixture: zone 0 carries model_source EFFECTIVE");
    /* Dirty the bytes the loss model will occupy in the v29 element: only the explicit step can clear them. */
    memset(blob + len, 0x5A, sizeof(blob) - len);

    static zones_cfg_t out;
    const char *reason = NULL;
    zones_decode_result_t r = zones_config_json_decode_blob(blob, len, &out, &reason);
    TEST_CHECK(r == ZONES_DECODE_OK, "zones v28 fixture: decodes (migrated through the v28 tail case)");
    if (r != ZONES_DECODE_OK) {
        printf("  reason: %s\n", reason ? reason : "(null)");
        return;
    }
    TEST_CHECK(out.version == ZONES_CFG_VERSION, "zones v28 fixture: migrated struct is current version");
    for (int z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        TEST_CHECK(out.zones[z].loss_source == ZONE_LOSS_SOURCE_NONE && out.zones[z].loss_alpha == 0.0f &&
                       out.zones[z].loss_beta == 0.0f && out.zones[z].loss_t_amb_c == 0.0f &&
                       out.zones[z].loss_t_lo_c == 0.0f && out.zones[z].loss_t_hi_c == 0.0f,
                   "zones v28 fixture: every zone comes out with NO loss model");
    }
    TEST_CHECK(out.zones[0].model_source == ZONE_MODEL_SOURCE_EFFECTIVE && out.zones[1].model_source == ZONE_MODEL_SOURCE_NONE,
               "zones v28 fixture: the real v28 model_source values are kept (not re-derived)");
    TEST_CHECK(out.zones[0].tc_sheath_tau_s == 90 && out.zones[0].model_k_dc == 31.96f &&
                   strcmp(out.zones[0].name, "ZoneA") == 0 && out.zones[0].pid_kp == 3.5f,
               "zones v28 fixture: real v28 fields carried unchanged");

    blob[30] ^= 0x01u;
    r = zones_config_json_decode_blob(blob, len, &out, &reason);
    TEST_CHECK(r == ZONES_DECODE_CORRUPT, "zones v28 fixture: a flipped byte fails the v28 CRC gate");
    blob[30] ^= 0x01u;
}

/* docs/CONFIG_MIGRATION_CHAIN.md sec 5: the one D1 step (v29 -> v30, kiln_volume_dl) against a
 * real-CRC v29 blob (cfg_blobs/zones_v29.bin, see its .md). Its padding bytes at offset 6..7 (where v30 keeps
 * kiln_volume_dl) are 0xFF on purpose: the step must set the kiln size to 0 = not entered and never adopt them. */
#define ZBG_V29_FIXTURE_REL "cfg_blobs/zones_v29.bin"

static void test_zones_v29_fixture_migrates_through_the_step(void)
{
    TEST_SECTION("zones v29 fixture: migrates through the 29->30 step, kiln size unknown, padding never adopted");
    char *path = test_resolve_from_here(__FILE__, ZBG_V29_FIXTURE_REL);
    TEST_CHECK(path != NULL, "zones v29 fixture: resolve path");
    if (!path) {
        return;
    }
    static uint8_t blob[sizeof(zones_cfg_t) + 16];
    size_t len = 0;
    FILE *f = fopen(path, "rb");
    TEST_CHECK(f != NULL, "zones v29 fixture: cfg_blobs/zones_v29.bin opens");
    if (f) {
        len = fread(blob, 1, sizeof(blob), f);
        fclose(f);
    }
    free(path);
    TEST_CHECK(len == sizeof(zones_cfg_v29_t), "zones v29 fixture: length is sizeof(zones_cfg_v29_t)");
    TEST_CHECK(blob[0] == 29, "zones v29 fixture: version byte is 29");
    if (len != sizeof(zones_cfg_v29_t)) {
        return;
    }
    TEST_CHECK(blob[6] == 0xFF && blob[7] == 0xFF, "zones v29 fixture: the padding bytes are dirty (0xFF)");
    static zones_cfg_t out;
    const char *reason = NULL;
    zones_decode_result_t r = zones_config_json_decode_blob(blob, len, &out, &reason);
    TEST_CHECK(r == ZONES_DECODE_OK, "zones v29 fixture: decodes (migrated through the v29 -> v30 step)");
    if (r != ZONES_DECODE_OK) {
        printf("  reason: %s\n", reason ? reason : "(null)");
        return;
    }
    TEST_CHECK(out.version == ZONES_CFG_VERSION, "zones v29 fixture: migrated struct is current version");
    TEST_CHECK(out.kiln_volume_dl == 0, "zones v29 fixture: kiln size is unknown after the step (padding not adopted)");
    TEST_CHECK(out.zones[0].model_source == ZONE_MODEL_SOURCE_EFFECTIVE && out.zones[0].tc_sheath_tau_s == 90 &&
                   out.zones[0].model_k_dc == 31.96f && strcmp(out.zones[0].name, "ZoneA") == 0 &&
                   out.zones[0].pid_kp == 3.5f,
               "zones v29 fixture: real v29 fields carried unchanged");
    blob[30] ^= 0x01u;
    r = zones_config_json_decode_blob(blob, len, &out, &reason);
    TEST_CHECK(r == ZONES_DECODE_CORRUPT, "zones v29 fixture: a flipped byte fails the v29 CRC gate");
    blob[30] ^= 0x01u;
}

/* D2 expiry: a version below ZONES_CFG_MIGRATION_EXPIRY_FLOOR is refused as
 * too old to consume, at its own correct length, never migrated. */
static void test_zones_below_expiry_floor_refused(void)
{
    _Static_assert(ZONES_CFG_MIGRATION_EXPIRY_FLOOR == ZONES_CFG_VERSION - 8, "plan sec 4.2 floor");
    static uint8_t blob[sizeof(zones_cfg_v18_t)];
    memset(blob, 0, sizeof(blob));
    blob[0] = (uint8_t)(ZONES_CFG_MIGRATION_EXPIRY_FLOOR - 1);
    static zones_cfg_t out;
    const char *reason = NULL;
    TEST_CHECK(blob[0] == 21, "zones expiry: floor - 1 is v21 at ZONES_CFG_VERSION 30");
    zones_decode_result_t r = zones_config_json_decode_blob(blob, sizeof(zones_cfg_v18_t), &out, &reason);
    TEST_CHECK(r == ZONES_DECODE_CORRUPT, "zones expiry: v21 blob refused");
    TEST_CHECK(reason && strstr(reason, "expiry floor") != NULL, "zones expiry: reason names the expiry floor");
}


/* C1 review fix: the packages of a REAL pre-C1 backup (cfg_blobs/kiln_pre_c1_packages.jsonl, see its .md) must
 * verify through the REAL canonicalisers, the same decision kiln_cfg_store.c's import makes (the host exe that
 * tests the import stubs the canonicaliser, so this is where the real hash forms are pinned). A v26 slot
 * was hashed by the pre-C1 firmware in the v27 form (raw tau padding, no model_source): neither the current
 * form nor pre_v27 matches it, only pre_v28 of the RAW bytes. */
static uint32_t zbg_pkg_hash(uint16_t schema, const uint8_t *esp, size_t esp_len, const uint8_t *pico, uint16_t n)
{
    static uint8_t buf[4096];
    size_t off = 0;
    buf[off++] = (uint8_t)schema;
    buf[off++] = (uint8_t)(schema >> 8);
    buf[off++] = (uint8_t)esp_len;
    buf[off++] = (uint8_t)(esp_len >> 8);
    memcpy(buf + off, esp, esp_len);
    off += esp_len;
    buf[off++] = (uint8_t)n;
    buf[off++] = (uint8_t)(n >> 8);
    memcpy(buf + off, pico, (size_t)n * 8u);
    off += (size_t)n * 8u;
    return esp_crc32_le(0, buf, (uint32_t)off);
}

static void test_real_pre_c1_kiln_packages_verify_through_the_real_canonicalisers(void)
{
    TEST_SECTION("kiln package hashes -- the three packages of a real pre-C1 backup verify through the REAL "
                 "canonical / pre_v27 / pre_v28 forms (v26 slots need pre_v28 of the raw bytes)");
    char *path = test_resolve_from_here(__FILE__, "cfg_blobs/kiln_pre_c1_packages.jsonl");
    TEST_CHECK(path != NULL, "fixture path resolves");
    if (!path) {
        return;
    }
    FILE *f = fopen(path, "rb");
    free(path);
    TEST_CHECK(f != NULL, "fixture opens");
    if (!f) {
        return;
    }
    static char line[8192];
    int slots = 0, v26_slots = 0;
    while (fgets(line, sizeof(line), f)) {
        const char *h = strstr(line, "\"esp_blob_hex\":\"");
        const char *sc = strstr(line, "\"pkg_schema\":");
        const char *ph = strstr(line, "\"pkg_hash\":\"0x");
        const char *pi = strstr(line, "\"pico\":[");
        if (!h || !sc || !ph || !pi) {
            continue;
        }
        h += strlen("\"esp_blob_hex\":\"");
        static uint8_t raw_bytes[sizeof(zones_cfg_t) + 8];
        size_t raw_len = 0;
        while (h[0] && h[1] && h[0] != '"' && raw_len < sizeof(raw_bytes)) {
            char hx[3] = {h[0], h[1], 0};
            raw_bytes[raw_len++] = (uint8_t)strtoul(hx, NULL, 16);
            h += 2;
        }
        const uint16_t schema = (uint16_t)strtoul(sc + strlen("\"pkg_schema\":"), NULL, 10);
        const uint32_t declared = (uint32_t)strtoul(ph + strlen("\"pkg_hash\":\"0x"), NULL, 16);
        static uint8_t pico[1024 * 8];
        uint16_t pn = 0;
        const char *e = pi;
        while ((e = strstr(e, "{\"id\":")) != NULL && pn < 1024) {
            unsigned id = 0, type = 0, flags = 0;
            unsigned long long bits = 0;
            if (sscanf(e, "{\"id\":%u,\"type\":%u,\"flags\":%u,\"value_bits\":%llu}", &id, &type, &flags, &bits) != 4) {
                break;
            }
            uint8_t *q = &pico[pn * 8u];
            q[0] = (uint8_t)id; q[1] = (uint8_t)(id >> 8); q[2] = (uint8_t)type; q[3] = (uint8_t)flags;
            q[4] = (uint8_t)bits; q[5] = (uint8_t)(bits >> 8); q[6] = (uint8_t)(bits >> 16); q[7] = (uint8_t)(bits >> 24);
            pn++;
            e += 6;
        }
        /* The fixture slots were hashed by pre-v29 firmware: a v28-sized (896 B) blob, no loss tail. */
        TEST_CHECK(raw_len == sizeof(zones_cfg_v28_t) && pn > 0, "fixture package decodes");
        if (raw_len != sizeof(zones_cfg_v28_t) || pn == 0) {
            continue;
        }
        /* The production seam: decode (migrate) the raw blob, then the form the writing firmware hashed it in. */
        static zones_cfg_t cand;
        const char *why = "";
        TEST_CHECK(zones_config_json_decode_blob(raw_bytes, raw_len, &cand, &why) == ZONES_DECODE_OK,
                   "fixture blob decodes through the real decoder");
        const uint8_t ver = raw_bytes[0];
        static uint8_t form[ZONES_CONFIG_BLOB_MAX_SIZE];
        size_t l = 0;
        bool cur = zones_config_export_canonical(&cand, form, sizeof(form), &l) &&
                   zbg_pkg_hash(schema, form, l, pico, pn) == declared;
        bool f0 = zones_config_export_canonical_older_firmware(&cand, raw_bytes, raw_len, 0, form, sizeof(form), &l) &&
                  zbg_pkg_hash(schema, form, l, pico, pn) == declared;
        bool f1 = zones_config_export_canonical_older_firmware(&cand, raw_bytes, raw_len, 1, form, sizeof(form), &l) &&
                  zbg_pkg_hash(schema, form, l, pico, pn) == declared;
        slots++;
        if (ver == 26) {
            v26_slots++;
            TEST_CHECK(!cur && !f0 && f1,
                       "v26 slot (hashed by the pre-C1 v27 firmware): only form 1 (raw tau padding, no model_source) reproduces its hash");
        } else {
            TEST_CHECK(!cur && f0 && !f1, "v27 slot: form 0 (pre_v28) reproduces its hash; the current form differs");
        }
    }
    fclose(f);
    TEST_CHECK(slots == 3 && v26_slots == 2, "fixture holds the three slots (one v27, two v26)");
}

/* The kiln_cfg_store host tests stub the canonicaliser; this pins the properties that stub relies on, against the
 * REAL functions: for a v26 blob with non-zero tau padding the decoded (current) form ignores that padding, while
 * form 0 (pre_v27), form 1 (pre_v28 with the RAW tau bytes) and the current form are pairwise different. */
static void test_real_canonical_forms_of_a_v26_blob_with_tau_padding(void)
{
    TEST_SECTION("canonical forms of a v26 blob with tau padding: current ignores it, the legacy forms differ");
    static uint8_t raw[sizeof(zones_cfg_v26_t)];
    char *path = test_resolve_from_here(__FILE__, "cfg_blobs/zones_v26.bin");
    FILE *f = path ? fopen(path, "rb") : NULL;
    free(path);
    size_t n = f ? fread(raw, 1, sizeof(raw), f) : 0;
    if (f) {
        fclose(f);
    }
    TEST_CHECK(n == sizeof(raw) && raw[0] == 26, "v26 fixture loads");
    /* non-zero tau padding in zone 0, CRC restamped (v26 CRC = over the bytes with the crc field zeroed) */
    const size_t tau_off = offsetof(zones_cfg_v27_t, zones) + offsetof(zone_cfg_v27_t, tc_sheath_tau_s);
    raw[tau_off] = 0x34;
    raw[tau_off + 1] = 0x12;
    {
        static const uint8_t zero4[4] = {0};
        uint32_t c = esp_crc32_le(0, raw, offsetof(zones_cfg_v26_t, crc32));
        c = esp_crc32_le(c, zero4, sizeof(zero4));
        memcpy(raw + offsetof(zones_cfg_v26_t, crc32), &c, sizeof(c));
    }
    static zones_cfg_t cand;
    const char *why = "";
    TEST_CHECK(zones_config_json_decode_blob(raw, sizeof(raw), &cand, &why) == ZONES_DECODE_OK, "decodes");
    TEST_CHECK(cand.zones[0].tc_sheath_tau_s == 0, "decoded v26 has no sheath tau (padding is not a setting)");
    static uint8_t fa[ZONES_CONFIG_BLOB_MAX_SIZE], f0[ZONES_CONFIG_BLOB_MAX_SIZE], f1[ZONES_CONFIG_BLOB_MAX_SIZE];
    size_t la = 0, l0 = 0, l1 = 0;
    TEST_CHECK(zones_config_export_canonical(&cand, fa, sizeof(fa), &la), "current form exports");
    TEST_CHECK(zones_config_export_canonical_older_firmware(&cand, raw, sizeof(raw), 0, f0, sizeof(f0), &l0) &&
                   zones_config_export_canonical_older_firmware(&cand, raw, sizeof(raw), 1, f1, sizeof(f1), &l1),
               "forms 0 and 1 export");
    TEST_CHECK(l0 < l1 && l1 < la, "form 0 (no tau, no model_source) < form 1 (tau kept) < current in length");
    TEST_CHECK(memchr(f1, 0x34, l1) != NULL, "form 1 carries the raw tau padding byte");
    static uint8_t again[ZONES_CONFIG_BLOB_MAX_SIZE];
    size_t l2 = 0;
    TEST_CHECK(!zones_config_export_canonical_older_firmware(&cand, raw, sizeof(raw), 2, again, sizeof(again), &l2),
               "there is no form 2");
}

/* HIGH-3: the real v28 (and v27) fixture blobs through the REAL decode and canonical path. The v28 values below were
 * computed by the PRE-C3 code (origin/dev f39128f85, ZONES_CFG_VERSION 28): zones_cfg_t was then the v28 struct, so the
 * raw 896-byte blob was memcpy'd into it and zones_config_export_canonical() ran on it, giving a 863-byte canonical
 * form with CRC 8d0285c0; the package hash (schema 1) with no Pico params is a0f43086 and with the one Pico param
 * {id 0x0104, type 3 (f32), flags 1, bits 0x44A28000 (1300.0)} is dc8f47f3. The new firmware must reproduce them from
 * the DECODED candidate, or every existing pkg_hash and exported package stops verifying. */
static void test_real_v28_blob_reproduces_the_pre_c3_hash(void)
{
    TEST_SECTION("HIGH-3: the real v28 fixture, decoded, hashes in form 0 exactly as the pre-C3 firmware did");
    static uint8_t raw[sizeof(zones_cfg_v28_t)];
    char *path = test_resolve_from_here(__FILE__, "cfg_blobs/zones_v28.bin");
    FILE *f = path ? fopen(path, "rb") : NULL;
    free(path);
    size_t n = f ? fread(raw, 1, sizeof(raw), f) : 0;
    if (f) {
        fclose(f);
    }
    TEST_CHECK(n == sizeof(raw) && raw[0] == 28, "v28 fixture loads (896 B, version 28)");
    static zones_cfg_t cand;
    const char *why = "";
    TEST_CHECK(zones_config_json_decode_blob(raw, sizeof(raw), &cand, &why) == ZONES_DECODE_OK, "v28 blob decodes");
    TEST_CHECK(cand.version == ZONES_CFG_VERSION, "decoded candidate is current-version");
    /* every v28 field lands at the right place (a raw memcpy over the v29 struct would not): spot-check the fields the
     * old memcpy mangled -- zone 1 and zone 2 sit at 272-byte strides now, and the tail fields moved */
    const zones_cfg_v28_t *src = (const zones_cfg_v28_t *)raw;
    for (int z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        TEST_CHECK(memcmp(cand.zones[z].name, src->zones[z].name, sizeof(src->zones[z].name)) == 0 &&
                       cand.zones[z].model_k_dc == src->zones[z].model_k_dc &&
                       cand.zones[z].tc_sheath_tau_s == src->zones[z].tc_sheath_tau_s &&
                       cand.zones[z].loss_source == 0,
                   "zone fields carried from the v28 layout, loss model none");
    }
    TEST_CHECK(cand.pc_link_abort_silence_ms == src->pc_link_abort_silence_ms &&
                   cand.timing_profile_count == src->timing_profile_count,
               "tail fields carried from the v28 layout");
    static uint8_t form[ZONES_CONFIG_BLOB_MAX_SIZE];
    size_t l = 0;
    TEST_CHECK(zones_config_export_canonical_older_firmware(&cand, raw, sizeof(raw), 0, form, sizeof(form), &l),
               "form 0 exports");
    TEST_CHECK(l == 863u && esp_crc32_le(0, form, (uint32_t)l) == 0x8d0285c0u,
               "v28 canonical form is byte-identical to the pre-C3 firmware's (len 863, crc 8d0285c0)");
    const uint8_t pico[8] = {0x04, 0x01, 0x03, 0x01, 0x00, 0x80, 0xA2, 0x44};
    TEST_CHECK(zbg_pkg_hash(1, form, l, pico, 0) == 0xa0f43086u, "package hash, no Pico params: a0f43086 (pre-C3)");
    TEST_CHECK(zbg_pkg_hash(1, form, l, pico, 1) == 0xdc8f47f3u, "package hash, one Pico param: dc8f47f3 (pre-C3)");
    size_t lc = 0;
    TEST_CHECK(zones_config_export_canonical(&cand, form, sizeof(form), &lc) && lc > l,
               "the current form is longer (carries the loss model)");
    TEST_CHECK(!zones_config_export_canonical_older_firmware(&cand, raw, sizeof(raw), 1, form, sizeof(form), &l),
               "a v28 blob has no form 1");

    TEST_SECTION("HIGH-3: the real v27 fixture decodes and its form 0 is the pre_v28 form");
    static uint8_t raw27[sizeof(zones_cfg_v27_t)];
    path = test_resolve_from_here(__FILE__, "cfg_blobs/zones_v27.bin");
    f = path ? fopen(path, "rb") : NULL;
    free(path);
    n = f ? fread(raw27, 1, sizeof(raw27), f) : 0;
    if (f) {
        fclose(f);
    }
    static zones_cfg_t c27;
    TEST_CHECK(n == sizeof(raw27) && raw27[0] == 27 &&
                   zones_config_json_decode_blob(raw27, sizeof(raw27), &c27, &why) == ZONES_DECODE_OK,
               "v27 fixture decodes");
    static uint8_t via_seam[ZONES_CONFIG_BLOB_MAX_SIZE], direct[ZONES_CONFIG_BLOB_MAX_SIZE];
    size_t ls = 0, ld = 0;
    TEST_CHECK(zones_config_export_canonical_older_firmware(&c27, raw27, sizeof(raw27), 0, via_seam, sizeof(via_seam), &ls) &&
                   (c27.version = 27, zones_config_export_canonical_pre_v28(&c27, direct, sizeof(direct), &ld)) && ls == ld &&
                   memcmp(via_seam, direct, ls) == 0,
               "v27 form 0 == pre_v28 of the decoded candidate");
}

void run_test_zones_blob_golden(void)
{
    test_zones_blob_golden_matches_firmware_layout();
    test_zones_v26_fixture_migrates_through_the_step();
    test_zones_v27_fixture_migrates_through_the_step();
    test_model_source_backfill_gate_is_a_literal();
    test_zones_v28_fixture_migrates_through_the_step();
    test_zones_v29_fixture_migrates_through_the_step();
    test_real_pre_c1_kiln_packages_verify_through_the_real_canonicalisers();
    test_real_canonical_forms_of_a_v26_blob_with_tau_padding();
    test_real_v28_blob_reproduces_the_pre_c3_hash();
    test_zones_below_expiry_floor_refused();
}
