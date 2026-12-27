// E5 (docs/AUTOTUNE_ALL_ZONES.md 7.5 cases 18-19): the atomic all-zones Accept commit (autotune_az_accept.c) against an in-memory zones store whose
// setters, snapshot, restore and save mirror the real ones (validation, claim check, one flash image). The store keeps a RAM image and a FLASH image:
// the save copies RAM to flash, a failure leaves flash alone, and the snapshot/restore pair is the one the real commit uses.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_test_failures = 0;
int g_test_count = 0;
#include "test_common.h"

#include "../drivers/control/autotune_engine.h"
#include "../drivers/persist/zones_config_accessors.h"
#include "../drivers/persist/zones_config_json.h"

typedef struct {
    float model_k, model_tau, model_l, kp, ki, kd, fit_t, fit_amb, base_k, diag;
    uint8_t source, loss_source;
    float loss_alpha, loss_beta, loss_amb, loss_lo, loss_hi;
    float cell[MAX31856_CHANNEL_COUNT], cell_tau[MAX31856_CHANNEL_COUNT], cell_dead[MAX31856_CHANNEL_COUNT];
} fz_t;
static fz_t s_ram[3], s_flash[3], s_snap[3];
static int s_save_calls, s_save_fail, s_claim_busy, s_reject_pid_zone = -1, s_journal, s_save_written_but_failed;
bool kiln_cfg_swap_zone_edits_at_risk(void) { return s_journal != 0; }
uint8_t zones_config_get_thermo_count(void) { return 3; }
bool zones_config_persisted_equals_ram(void) { return memcmp(s_ram, s_flash, sizeof(s_ram)) == 0; }

void zones_config_get_full_copy(zones_cfg_t *out) { (void)out; memcpy(s_snap, s_ram, sizeof(s_ram)); }
void zones_config_restore_snapshot_no_save(const zones_cfg_t *snap) { (void)snap; memcpy(s_ram, s_snap, sizeof(s_ram)); }
bool zones_config_save_now(void)
{
    s_save_calls++;
    if (s_save_written_but_failed) { memcpy(s_flash, s_ram, sizeof(s_ram)); return false; }
    if (s_save_fail) return false;
    memcpy(s_flash, s_ram, sizeof(s_ram));
    return true;
}
bool zones_config_set_loss_model_no_save(uint8_t z, uint8_t src, float a, float b, float amb, float lo, float hi)
{
    if (z >= 3 || !zone_loss_params_valid(src, a, b, amb, lo, hi) || s_claim_busy) return false;
    if (!zone_loss_fit_temp_ok(src, amb, hi, s_ram[z].fit_t) || (src != ZONE_LOSS_SOURCE_NONE && !(s_ram[z].model_k > 0.0f))) return false;
    s_ram[z].loss_source = src; s_ram[z].loss_alpha = a; s_ram[z].loss_beta = b; s_ram[z].loss_amb = amb; s_ram[z].loss_lo = lo; s_ram[z].loss_hi = hi;
    return true;
}
zones_set_result_t zones_config_set_model_no_save_checked(uint8_t z, float k, float tau, float l)
{
    if (z >= 3 || !isfinite(k) || !isfinite(tau) || !isfinite(l) || k < 0 || tau < 0 || l < 0 || k > ZONE_MODEL_K_MAX) return ZONES_SET_REJECTED;
    if (s_claim_busy) return ZONES_SET_BUSY_RUNNING;
    s_ram[z].model_k = k; s_ram[z].model_tau = tau; s_ram[z].model_l = l; s_ram[z].source = ZONE_MODEL_SOURCE_ISOLATED;
    return ZONES_SET_OK;
}
bool zones_config_set_model_source_no_save(uint8_t z, uint8_t src) { if (z >= 3 || src > ZONE_MODEL_SOURCE_EFFECTIVE) return false; s_ram[z].source = src; return true; }
zones_set_result_t zones_config_set_pid_no_save_checked(uint8_t z, float kp, float ki, float kd)
{
    if (z >= 3 || (int)z == s_reject_pid_zone || !isfinite(kp) || !isfinite(ki) || !isfinite(kd) || kp < 0 || ki < 0 || kd < 0 || kp > ZONE_PID_GAIN_MAX || ki > ZONE_PID_GAIN_MAX) return ZONES_SET_REJECTED;
    if (s_claim_busy) return ZONES_SET_BUSY_RUNNING;
    s_ram[z].kp = kp; s_ram[z].ki = ki; s_ram[z].kd = kd;
    return ZONES_SET_OK;
}
bool zones_config_set_model_fit_context_no_save(uint8_t z, float t, float amb)
{
    if (z >= 3 || !zones_config_model_fit_temp_valid(t) || !zones_config_model_fit_temp_valid(amb) || s_claim_busy) return false;
    if (!zone_loss_fit_temp_ok(s_ram[z].loss_source, s_ram[z].loss_amb, s_ram[z].loss_hi, t)) return false;
    s_ram[z].fit_t = t; s_ram[z].fit_amb = amb;
    return true;
}
bool zones_config_set_autotune_baseline_k_dc_no_save(uint8_t z, float k) { if (z >= 3 || !isfinite(k) || k < 0) return false; s_ram[z].base_k = k; return true; }
bool zones_config_set_coupling_diag_k_dc_no_save(uint8_t z, float k) { if (z >= 3 || !isfinite(k) || k < 0 || s_claim_busy) return false; s_ram[z].diag = k; return true; }
bool zones_config_set_coupling_cell_no_save(uint8_t z, uint8_t n, float c, float tau, float dead)
{
    if (z >= 3 || n >= MAX31856_CHANNEL_COUNT) return false;
    if (n == z) return c == 0.0f && tau == 0.0f && dead == 0.0f;
    s_ram[z].cell[n] = c; s_ram[z].cell_tau[n] = tau; s_ram[z].cell_dead[n] = dead;
    return true;
}

bool zones_config_get_coupling(uint8_t z, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (z >= 3) return false;
    for (int j = 0; j < MAX31856_CHANNEL_COUNT; j++) out_row[j] = s_ram[z].cell[j];
    return true;
}
bool zones_config_get_coupling_diag_k_dc(uint8_t z, float *out) { if (z >= 3) return false; *out = s_ram[z].diag; return true; }

#include "../drivers/control/autotune_az_accept.c"
#include "../drivers/control/zone_coupling_solve.c"

/* The hold feedforward of zone z in a two-zone system (zones 0 and 2 qualify) at 55 C over 25 C, K as the zones' ff K (the model K). */
static float hold_u(uint8_t z)
{
    zone_coupling_neighbor_t zn[MAX31856_CHANNEL_COUNT];
    memset(zn, 0, sizeof(zn));
    zn[0].qualifies = true; zn[0].ff_k_dc = s_ram[0].model_k;
    zn[2].qualifies = true; zn[2].ff_k_dc = s_ram[2].model_k;
    zone_coupling_hold_cache_t cache;
    memset(&cache, 0, sizeof(cache));
    uint16_t sig = 0;
    bool used = false, inf = false, chg = false;
    coupling_solve_reason_t reason;
    return zone_coupling_solve_hold(true, s_ram[z].model_k, z, true, zn, 3, 55.0f, 25.0f, &used, &inf, &reason, &chg, &cache, &sig);
}

static void seed(void)
{
    memset(s_ram, 0, sizeof(s_ram)); memset(s_flash, 0, sizeof(s_flash));
    s_save_calls = s_save_fail = s_claim_busy = s_journal = s_save_written_but_failed = 0; s_reject_pid_zone = -1;
    for (int z = 0; z < 3; z++) { /* an old STEP-era record: a model, gains, a stale coupling matrix and diagonal */
        s_ram[z].model_k = 40.0f; s_ram[z].model_tau = 900.0f; s_ram[z].model_l = 30.0f; s_ram[z].source = ZONE_MODEL_SOURCE_ISOLATED;
        s_ram[z].kp = 0.01f; s_ram[z].ki = 0.00001f; s_ram[z].kd = 5.0f; s_ram[z].diag = 55.0f; s_ram[z].fit_t = 500.0f; s_ram[z].fit_amb = 20.0f; s_ram[z].base_k = 40.0f;
        for (int j = 0; j < 3; j++) if (j != z) { s_ram[z].cell[j] = 0.2f; s_ram[z].cell_tau[j] = 300.0f; s_ram[z].cell_dead[j] = 20.0f; }
    }
    memcpy(s_flash, s_ram, sizeof(s_ram));
}
static az_result_t good(uint8_t z, float k)
{
    az_result_t r;
    memset(&r, 0, sizeof(r));
    r.kind = AUTOTUNE_AZ_RES_FULL; r.zone = z; r.k = k; r.kprime = 0.05f; r.tau_s = 1200.0f; r.l_s = 90.0f; r.alpha = 0.002f; r.beta = 2.0e-11f; r.w = 1.0f;
    r.kp = 0.02f; r.ti_s = 800.0f; r.flags = AUTOTUNE_AZ_RF_TWO_POINT; r.ku = r.tu_s = NAN;
    return r;
}
static az_accept_plan_t plan(uint8_t mask)
{
    az_accept_plan_t p;
    memset(&p, 0, sizeof(p));
    p.tuned_mask = mask; p.t_test_c = 1000.0f; p.t_amb_c = 20.0f; p.t_cp_c = 600.0f;
    for (uint8_t z = 0; z < 3; z++) p.res[z] = good(z, 100.0f + 10.0f * z);
    return p;
}
static bool zone_untouched(int z) { return memcmp(&s_ram[z], &s_flash[z], sizeof(fz_t)) == 0 && s_ram[z].kp == 0.01f && s_ram[z].model_k == 40.0f; }

int main(void)
{
    TEST_SECTION("E5 case 18: the write is all zones or nothing");
    uint8_t n = 99;
    az_accept_info_t info;
    seed();
    az_accept_plan_t p = plan(0x07u);
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OK && n == 3 && s_save_calls == 1, "three zones, ONE save");
    TEST_CHECK(s_flash[0].model_k == 100.0f && s_flash[2].model_k == 120.0f && s_flash[1].source == ZONE_MODEL_SOURCE_EFFECTIVE, "model written to flash, source EFFECTIVE");
    TEST_CHECK(fabsf(s_flash[1].kp - 0.02f) < 1e-9f && fabsf(s_flash[1].ki - 0.02f / 800.0f) < 1e-12f && s_flash[1].kd == 0.0f, "gains: kp, ki = kp / Ti, kd 0");
    TEST_CHECK(s_flash[0].fit_t == 1000.0f && s_flash[0].fit_amb == 20.0f && s_flash[2].base_k == 120.0f, "fit context T_test, adaptive baseline K");
    TEST_CHECK(s_flash[0].loss_source == ZONE_LOSS_SOURCE_DWELL && s_flash[0].loss_hi == 1000.0f && s_flash[0].loss_lo == 600.0f, "loss model written");

    seed();
    s_reject_pid_zone = 1; /* the zones store refuses zone 2's gains (zone 1 index) after zone 1 was already written in RAM */
    p = plan(0x07u);
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_REJECTED && n == 0, "a rejected zone refuses the set");
    TEST_CHECK(s_save_calls == 0 && zone_untouched(0) && zone_untouched(1) && zone_untouched(2) && s_ram[0].diag == 55.0f && s_ram[0].cell[1] == 0.2f,
               "case 18: zone 1 was written before zone 2 failed, yet RAM and flash show nothing of the set (snapshot restored, no save)");
    seed();
    s_save_fail = 1;
    p = plan(0x07u);
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_SAVE_FAILED && s_save_calls == 1 && zone_untouched(0) && zone_untouched(1) && zone_untouched(2),
               "case 18: a failed save restores RAM, flash unchanged");
    seed();
    s_claim_busy = 1;
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_BUSY && zone_untouched(0) && s_save_calls == 0, "a run holding the heat claim -> BUSY, nothing written");

    TEST_SECTION("E5: only acceptable kinds are written");
    seed();
    p = plan(0x07u);
    p.res[1].kind = AUTOTUNE_AZ_RES_REFUSED; p.res[1].kp = p.res[1].ti_s = NAN;
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_NOT_ACCEPTABLE && s_save_calls == 0 && zone_untouched(0) && zone_untouched(2), "a REFUSED zone refuses the whole set");
    for (int variant = 0; variant < 6; variant++) {
        seed();
        p = plan(0x01u);
        if (variant == 0) p.res[0].kind = AUTOTUNE_AZ_RES_NONE;
        if (variant == 1) p.res[0].flags |= AUTOTUNE_AZ_RF_BOUNDS;
        if (variant == 2) p.res[0].flags |= AUTOTUNE_AZ_RF_NO_L;
        if (variant == 3) p.res[0].kp = NAN;
        if (variant == 4) p.res[0].tau_s = NAN; /* no k': no valid model */
        if (variant == 5) p.res[0].kind = AUTOTUNE_AZ_RES_REFUSED;
        TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_NOT_ACCEPTABLE && zone_untouched(0), "NONE / BOUNDS / NO_L / no gains / no model / REFUSED are never written");
    }
    seed();
    p = plan(0x05u);
    p.res[0].kind = AUTOTUNE_AZ_RES_QUICK; p.res[2].kind = AUTOTUNE_AZ_RES_SKIPPED; p.res[0].flags |= AUTOTUNE_AZ_RF_LOW_CONF;
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OK && n == 2 && s_flash[0].kp == 0.02f && s_flash[2].kp == 0.02f, "QUICK, SKIPPED and LOW_CONFIDENCE zones are accepted");
    TEST_CHECK(zone_untouched(1) || (s_flash[1].kp == 0.01f && s_flash[1].diag == 55.0f && s_flash[1].cell[0] == 0.2f), "a zone outside the tuned set is not touched (model, gains, row)");
    seed();
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OK, "re-seeded control");
    p.tuned_mask = 0;
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_NOTHING, "an empty tuned set writes nothing");

    TEST_SECTION("E5 case 19: Accept clears the tuned set's coupling cells and diagonal");
    seed();
    p = plan(0x05u); /* zones 0 and 2 */
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OK, "accept zones 0 and 2");
    TEST_CHECK(s_flash[0].diag == 0.0f && s_flash[2].diag == 0.0f, "case 19: the diagonal of every tuned zone is cleared");
    TEST_CHECK(s_flash[0].cell[1] == 0.0f && s_flash[0].cell[2] == 0.0f && s_flash[0].cell_tau[1] == 0.0f && s_flash[0].cell_dead[2] == 0.0f &&
                   s_flash[2].cell[0] == 0.0f && s_flash[2].cell[1] == 0.0f,
               "case 19: every cell (coefficient, tau, dead time) of a tuned row is cleared");
    TEST_CHECK(s_flash[1].diag == 55.0f && s_flash[1].cell[0] == 0.0f && s_flash[1].cell[2] == 0.0f, "an untuned zone keeps its diagonal and its cells to other untuned zones, but not the cell into a tuned zone");
    TEST_CHECK(s_flash[0].model_k == 100.0f && s_flash[0].source == ZONE_MODEL_SOURCE_EFFECTIVE,
               "the stale diagonal can no longer override the new effective K: the diagonal falls back to model_k (0 = not measured) and the model is EFFECTIVE");

    seed();
    const float u_stale = hold_u(0); /* the stale matrix (diagonal 55, cells 0.2) with the OLD K 40 */
    p = plan(0x05u);
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OK, "accept again for the feedforward check");
    const float u_new = hold_u(0);
    TEST_CHECK_NEAR(u_new, (55.0f - 25.0f) / 100.0f, 1e-4, "case 19: the hold feedforward is dT / the NEW K (no stale diagonal or cells)");
    TEST_CHECK(fabsf(u_stale - u_new) > 0.05f, "the stale matrix gave a different (wrong) hold duty");


    TEST_SECTION("E5: store bounds are checked in pass 1 and named; journal; readback");
    const char *bw[] = {"K", "tau", "L", "Kp", "Ki"};
    for (int v = 0; v < 5; v++) {
        seed();
        p = plan(0x07u);
        if (v == 0) p.res[2].k = 25000.0f;         /* MIDCURVE-3: over the garbage ceiling ZONE_AUTOTUNE_RESULT_K_MAX (a K just over 5000 is stored scaled, see below) */
        if (v == 1) p.res[2].tau_s = 200000.0f;  /* over ZONE_AUTOTUNE_RESULT_TAU_MAX_S */
        if (v == 2) p.res[2].l_s = 90000.0f;
        if (v == 3) p.res[2].kp = 1500.0f;
        if (v == 4) { p.res[2].kp = 900.0f; p.res[2].ti_s = 0.5f; } /* ki = 1800 */
        az_accept_status_t st = autotune_az_accept_commit(&p, &n, &info);
        TEST_CHECK(st == AZ_ACC_OUT_OF_BOUNDS && info.zone == 2 && strcmp(info.what, bw[v]) == 0 && s_save_calls == 0 && zone_untouched(0) && zone_untouched(1),
                   "MED1: an out-of-bound value refuses the whole set in pass 1, naming zone and quantity, zones 1 and 2 untouched");
        TEST_CHECK(v != 0 || info.value == 25000.0f, "the refused value is reported");
    }
    seed(); p = plan(0x07u); p.res[2].k = 3000.0f; /* E3x: an overpowered small kiln's extrapolated K (above the old 2500 bound) is accepted and stored */
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OK && s_flash[2].model_k == 3000.0f, "E3x: K 3000 (over the old 2500 bound, inside ZONE_MODEL_K_MAX) is accepted and stored");
    TEST_SECTION("MIDCURVE-3: a measured model above the stored bounds is stored scaled, early slope K / tau kept");
    {
        const struct { float k, tau, s; const char *why; } sc[] = {
            {6000.0f, 5000.0f, 5000.0f / 6000.0f, "K above 5000"}, {3000.0f, 120000.0f, 86400.0f / 120000.0f, "tau above 86400"},
            {8285.0f, 86927.0f, 5000.0f / 8285.0f, "the real 586 C seed 0 middle zone (K binds)"}, {6000.0f, 100000.0f, 5000.0f / 6000.0f, "both over, K binds"},
            {4000.0f, 150000.0f, 86400.0f / 150000.0f, "both over, tau binds"}, {20000.0f, 172800.0f, 0.25f, "the garbage ceilings themselves"}};
        for (size_t i = 0; i < sizeof(sc) / sizeof(sc[0]); i++) {
            seed(); p = plan(0x07u); p.res[1].k = sc[i].k; p.res[1].tau_s = sc[i].tau; p.res[1].kp = 0.0034f; p.res[1].ti_s = 777.0f;
            p.res[1].flags |= AUTOTUNE_AZ_RF_TWO_POINT; p.res[1].l_s = 123.0f;
            TEST_CHECK(autotune_az_result_storable_inl(&p.res[1]), sc[i].why);
            TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OK && n == 3, sc[i].why);
            TEST_CHECK_NEAR(s_flash[1].model_k, sc[i].k * sc[i].s, sc[i].k * 1e-5, sc[i].why);
            TEST_CHECK_NEAR(s_flash[1].model_tau, sc[i].tau * sc[i].s, sc[i].tau * 1e-5, sc[i].why);
            TEST_CHECK(s_flash[1].model_k <= ZONE_MODEL_K_MAX && s_flash[1].model_tau <= ZONE_MODEL_TIME_MAX_S, "the stored pair never exceeds the store bounds");
            TEST_CHECK_NEAR(s_flash[1].model_k / s_flash[1].model_tau, sc[i].k / sc[i].tau, sc[i].k / sc[i].tau * 1e-5, "the early slope K / tau is kept");
            TEST_CHECK(s_flash[1].model_l == 123.0f && s_flash[1].kp == 0.0034f && s_flash[1].ki == 0.0034f / 777.0f && s_flash[1].kd == 0.0f, "dead time, Kp and Ti are stored unchanged");
            TEST_CHECK(s_flash[1].base_k == s_flash[1].model_k, "the adaptive baseline K is the scaled K");
            TEST_CHECK(s_flash[1].loss_source == ZONE_LOSS_SOURCE_NONE, "a scaled zone stores no loss curve (it belongs to the unscaled K)");
            TEST_CHECK(s_flash[1].diag == 0.0f && s_flash[1].cell[0] == 0.0f, "its coupling diagonal and cells stay cleared, so none disagrees with the scaled K");
            TEST_CHECK(s_flash[0].model_k == 100.0f && s_flash[0].loss_source == ZONE_LOSS_SOURCE_DWELL, "a result inside the bounds is stored exactly as before (K, loss curve)");
        }
        TEST_CHECK(autotune_az_store_scale_inl(5000.0f, 86400.0f) == 1.0f && autotune_az_store_scale_inl(100.0f, 900.0f) == 1.0f, "inside the bounds the factor is exactly 1");
    }
    seed(); s_journal = 1; p = plan(0x07u);
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_JOURNAL && s_save_calls == 0 && zone_untouched(0), "LOW5: a pending rollback journal refuses before any write");
    seed(); s_save_written_but_failed = 1; p = plan(0x07u);
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OK_READBACK && n == 3 && s_ram[0].model_k == 100.0f && s_flash[0].model_k == 100.0f,
               "LOW3: save failed but the file holds the new set -> RAM keeps the new set, reported as saved with a readback warning");
    seed(); s_save_fail = 1; p = plan(0x07u);
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_SAVE_FAILED && zone_untouched(0), "LOW3: save failed and the file is the old set -> RAM restored");
    seed(); p = plan(0x01u); p.res[0].flags &= ~AUTOTUNE_AZ_RF_TWO_POINT;
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OK && s_flash[0].loss_source == ZONE_LOSS_SOURCE_NONE && s_flash[0].model_k == 100.0f,
               "LOW8: without the dwell's two-point refit the loss model is not stored (and the old one is cleared)");

    TEST_SECTION("E5 LOW9 (E3u ruling): the stored dead time is the FF dead time (measured L + one window), never the gain-design L'");
    seed(); p = plan(0x03u); p.res[0].l_use_s = 200.0f; p.res[0].ff_l_s = 150.0f; p.res[1].l_use_s = NAN; p.res[1].ff_l_s = NAN;
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OK && s_flash[0].model_l == 150.0f && s_flash[1].model_l == 90.0f,
               "ff_l_s is stored when set (l_use_s is not), the measured L otherwise");
    seed(); p = plan(0x01u); p.res[0].ff_l_s = 90000.0f;
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OUT_OF_BOUNDS && strcmp(info.what, "L") == 0 && info.value == 90000.0f, "the bound check is on the stored L");
    seed(); p = plan(0x01u); p.res[0].kind = AUTOTUNE_AZ_RES_SKIPPED; p.res[0].flags |= AUTOTUNE_AZ_RF_REF_LOOP_WEAK;
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_NOT_ACCEPTABLE && zone_untouched(0), "LOW7c: a SKIPPED result carrying REF_LOOP_WEAK is not acceptable (the mask term)");

    TEST_SECTION("E5 case 19 variant: a qualifying untuned zone keeps no stale cell and loses no neighbour share");
    seed();
    p = plan(0x01u); /* zone 0 tuned; zones 1 and 2 untuned and qualifying */
    s_ram[1].cell[2] = 0.35f; s_ram[2].cell[1] = 0.30f; s_flash[1].cell[2] = 0.35f; s_flash[2].cell[1] = 0.30f; /* a measured 1<->2 pair */
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OK, "accept zone 0 only");
    TEST_CHECK(s_flash[1].cell[0] == 0.0f && s_flash[2].cell[0] == 0.0f && s_flash[1].cell_tau[0] == 0.0f && s_flash[2].cell_dead[0] == 0.0f,
               "LOW7: the column of the tuned zone is cleared in every untuned row (both directions)");
    TEST_CHECK(s_flash[1].cell[2] == 0.35f && s_flash[2].cell[1] == 0.30f && s_flash[1].diag == 55.0f && s_flash[2].diag == 55.0f,
               "pairs between untuned zones and their diagonals are untouched");
    TEST_CHECK(info.residual_coupling, "the residual measured pair is REPORTED (coupling_note), not silent");
    {   /* what the report is about: with the tuned zone's diagonal now 0 and zone 0 qualifying beside the pair, the solver refuses to assemble the matrix */
        zone_coupling_neighbor_t zn[MAX31856_CHANNEL_COUNT];
        memset(zn, 0, sizeof(zn));
        for (int k = 0; k < 3; k++) { zn[k].qualifies = true; zn[k].ff_k_dc = 40.0f; }
        zone_coupling_hold_cache_t c1;
        memset(&c1, 0, sizeof(c1));
        uint16_t sg1 = 0;
        bool um = false, inf = false, chg = false;
        coupling_solve_reason_t rs1;
        (void)zone_coupling_solve_hold(true, 40.0f, 1, true, zn, 3, 55.0f, 25.0f, &um, &inf, &rs1, &chg, &c1, &sg1);
        TEST_CHECK(rs1 == COUPLING_SOLVE_FALLBACK_MIXED_PROVENANCE && !um, "known limit: the pair falls back to the uncoupled feedforward while the tuned zone qualifies beside it");
    }
    seed();
    p = plan(0x07u);
    TEST_CHECK(autotune_az_accept_commit(&p, &n, &info) == AZ_ACC_OK && !info.residual_coupling, "a full set leaves no measured cell, nothing to report");

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) { printf("%d FAILURE(S)\n", g_test_failures); return 1; }
    printf("all passed\n");
    return 0;
}
