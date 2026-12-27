#include "cooling_service.h"

#include <math.h>
#include <string.h>

#include "autotune_engine.h"
#include "cooling_cfg.h"
#include "esp_attr.h" /* EXT_RAM_BSS_ATTR */
#include "esp_log.h"
#include "flash_hop.h" /* the executor stack is in PSRAM: the model write hops onto bx_flash_worker */
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h" /* portMUX_TYPE (the host stub does not pull it in from FreeRTOS.h) */
#include "kiln_io_owner.h"
#include "profile_executor.h"
#include "thermo_channel_read.h"
#include "thermo_combine.h"
#include "zones_config_accessors.h"
#include "zones_config_query.h"

static const char *TAG = "cooling_service";

#define COOLING_SAMPLE_TICKS 60u
#define COOLING_AMBIENT_C 20.0f /* fixed: the estimate moves under 2 minutes for any room from 15 to 35 C on the real cooldown */
/* The zones' heating time constant stands in for the cooling one only inside the range a kiln's real cooling constant can have. */
#define COOLING_TAU_MIN_S 1800.0f
#define COOLING_TAU_MAX_S 36000.0f

static EXT_RAM_BSS_ATTR cooling_est_t s_est; /* PSRAM: 2.9 kB */
static cooling_report_t s_report;            /* ~50 B */
static portMUX_TYPE s_mux;                   /* zero-initialised, set up on the first tick (an initialised one would sit in .data) */
static bool s_ready;
static uint32_t s_ticks;
static bool s_pending; /* a minute passed: a sample is owed */
static bool s_run_noted; /* H3: this run was noted without a snapshot; the sample stays owed until a snapshot arrives */
static volatile bool s_dirty;
static uint32_t s_cfg_gen;

static float median_tau_s(void)
{
    float taus[8];
    uint8_t n = 0;
    const uint8_t zc = zones_config_get_thermo_count();
    for (uint8_t zi = 0; zi < zc && zi < 8u; zi++) {
        float k = 0.0f, tau = 0.0f, dead = 0.0f;
        if (zones_config_get_model(zi, &k, &tau, &dead) && isfinite(tau) && tau >= COOLING_TAU_MIN_S && tau <= COOLING_TAU_MAX_S) {
            taus[n++] = tau;
        }
    }
    if (n == 0u) return 0.0f;
    for (uint8_t i = 1; i < n; i++) { /* insertion sort, n <= 8 */
        const float v = taus[i];
        int j = (int)i - 1;
        while (j >= 0 && taus[j] > v) { taus[j + 1] = taus[j]; j--; }
        taus[j + 1] = v;
    }
    return taus[n / 2u];
}

static void rebuild_report(void)
{
    cooling_model_t kiln;
    const bool have = cooling_cfg_get_model(&kiln);
    cooling_report_t r;
    cooling_report_make(&s_est, have ? &kiln : NULL, median_tau_s(), (float)zones_config_get_kiln_volume_dl() / 10.0f, (float)cooling_cfg_safe_open_dc() / 10.0f, COOLING_AMBIENT_C, &r);
    portENTER_CRITICAL(&s_mux);
    s_report = r;
    portEXIT_CRITICAL(&s_mux);
}

/* M4: only a relay a HEATING zone owns counts (the same rule as zone_owned_relay_mask(): the union of relay_mask over the zones). A vent fan
 * left on by a segment or a spare relay switched by hand does not block the banner. An unreadable relay state is blocked (the caller). */
static uint8_t heater_relay_mask(void)
{
    uint8_t m = 0;
    const uint8_t zc = zones_config_get_thermo_count();
    for (uint8_t zi = 0; zi < zc && zi < COOLING_MAX_ZONES; zi++) {
        uint8_t rm = 0;
        if (zones_config_get_relay_mask(zi, &rm)) m |= rm;
    }
    return m;
}

static bool heater_relay_on(bool *known)
{
    kiln_io_state_t st;
    memset(&st, 0, sizeof(st));
    *known = kiln_io_owner_command_read(&st) == ESP_OK;
    return *known && (st.relay_shadow & ((1u << KILN_IO_RELAY_COUNT) - 1u) & heater_relay_mask()) != 0u;
}

/* The zone readings of one snapshot (NULL: none, only the expected zones): each zone's combined, calibrated reading, plus J7 when it may serve as a
 * witness (a held value is not a fresh reading). zone_expect: every configured zone with a thermocouple. */
static void readings_from_snapshot(const ThermoChannelSnapshot *snap, cooling_in_t *in)
{
    memset(in, 0, sizeof(*in));
    const uint8_t zc = zones_config_get_thermo_count();
    uint32_t sig = 2166136261u; /* FNV-1a over the zone count and each zone's thermocouple mask: a changed configuration breaks the chains */
    sig = (sig ^ zc) * 16777619u;
    for (uint8_t zi = 0; zi < zc && zi < COOLING_MAX_ZONES; zi++) {
        uint8_t tmask = 0;
        bool zvalid = false;
        if (!zones_config_get_thermo_mask(zi, &tmask)) continue;
        sig = (sig ^ tmask) * 16777619u;
        if (tmask != 0u) in->zone_expect |= (uint8_t)(1u << zi); /* H2a: expected = configured with a thermocouple, valid or not */
        if (snap == NULL) continue;
        float c = thermo_combine(snap->raw_c, snap->ok, THERMO_SNAPSHOT_CHANNELS, tmask, &zvalid);
        if (!zvalid) continue;
        in->zone_mask |= (uint8_t)(1u << zi);
        in->zone_c[zi] = zones_config_apply_cal(zi, c);
    }
    in->cfg_sig = sig;
    if (snap == NULL) return;
    /* H1: J7 as a zone's own thermocouple is not a second opinion (the same rule as the executor's): never also a witness slot. */
    bool j7_is_zone = false;
    for (uint8_t zi = 0; zi < zc && zi < COOLING_MAX_ZONES; zi++) {
        uint8_t tm = 0;
        if (zones_config_get_thermo_mask(zi, &tm) && (tm & THERMO_MASK_SAFETY_TC) != 0u) j7_is_zone = true;
    }
    in->j7_ok = !j7_is_zone && thermo_j7_witness_usable() && snap->ok[THERMO_J7_CHANNEL] && !snap->held[THERMO_J7_CHANNEL];
    in->j7_c = snap->raw_c[THERMO_J7_CHANNEL];
}

/* The once-per-cooldown model save runs on bx_flash_worker (flash_hop_run), never on the PSRAM-stack executor task. */
typedef struct {
    cooling_model_t m;
    esp_err_t err;
} model_save_t;

static void model_save_job(void *arg)
{
    model_save_t *j = (model_save_t *)arg;
    j->err = cooling_cfg_set_model(&j->m);
}

static bool run_is_active(void)
{
    return profile_executor_state_is_running_or_paused() || autotune_engine_is_active_unlocked() || autotune_engine_allzones_active_unlocked();
}

static void service_init(void)
{
    s_mux = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;
    cooling_est_reset(&s_est);
    s_ready = true;
    s_dirty = true;
}

bool cooling_service_due(void)
{
    return s_pending && !run_is_active();
}

void cooling_service_feed(const ThermoChannelSnapshot *snap)
{
    if (!s_ready) service_init();
    if (++s_ticks % COOLING_SAMPLE_TICKS == 0u) s_pending = true;
    if (s_pending) {
        const bool run_active = run_is_active();
        cooling_in_t in;
        /* A sample needs a snapshot (the executor's own, or the kiln log's every 30 s, in every state, so an autotune or a pause is covered too).
         * During a run without one the run is noted ONCE (it clears the banner) and the sample stays owed: it is delivered by the next snapshot. */
        if (!run_active) s_run_noted = false;
        if (run_active && snap == NULL && !s_run_noted) {
            s_run_noted = true;
            readings_from_snapshot(NULL, &in);
            cooling_est_sample_in(&s_est, true, &in, false, (float)cooling_cfg_safe_open_dc() / 10.0f, COOLING_AMBIENT_C, s_ticks);
            s_dirty = true;
        }
        if (snap != NULL) {
            s_run_noted = false;
            s_pending = false;
            bool io_known = false;
            const bool relay_on = run_active ? false : heater_relay_on(&io_known);
            /* The snapshot is used during a run too: it feeds the sensors' references and chains. */
            readings_from_snapshot(snap, &in);
            /* An unreadable relay state is not "off": treat the sample as blocked rather than risk a time while heating. */
            cooling_est_sample_in(&s_est, run_active, &in, relay_on || (!run_active && !io_known), (float)cooling_cfg_safe_open_dc() / 10.0f,
                                  COOLING_AMBIENT_C, s_ticks);
            cooling_model_t m;
            if (cooling_est_take_model(&s_est, &m)) {
                model_save_t job = {.m = m, .err = ESP_FAIL};
                const esp_err_t hop = flash_hop_run(model_save_job, &job);
                const esp_err_t err = hop == ESP_OK ? job.err : hop;
                ESP_LOGI(TAG, "complete cooldown measured (a=%.3f b=%.5f per h): %s", (double)m.a_per_h, (double)m.b_per_h_c,
                         err == ESP_OK ? "stored" : "NOT stored");
            }
            s_dirty = true;
        }
    }
    if (cooling_cfg_generation() != s_cfg_gen) {
        s_cfg_gen = cooling_cfg_generation();
        s_dirty = true;
    }
    if (s_dirty) {
        s_dirty = false;
        rebuild_report();
    }
}

void cooling_service_get(cooling_report_t *out)
{
    if (!s_ready) {
        memset(out, 0, sizeof(*out));
        out->info.state = COOLING_NONE;
        out->info.safe_c = (float)cooling_cfg_safe_open_dc() / 10.0f;
        return;
    }
    portENTER_CRITICAL(&s_mux);
    *out = s_report;
    portEXIT_CRITICAL(&s_mux);
}

