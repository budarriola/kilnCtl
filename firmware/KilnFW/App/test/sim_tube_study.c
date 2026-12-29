// sim_tube_study -- docs/sim/TUBE_LAG_STUDY.md: how a thermocouple protection tube changes the thermal guards, the
// Pico guards, the all-zones autotune and firing results on the owner's kiln. MEASUREMENT ONLY: no gate, the exit code is 0
// unless a harness invariant breaks (a delay ring truncated, a run that never started).
//
// The plant is the owner-kiln preset (sim_kiln_preset_owner, 3 zones, ~10.5 kW) with one of three thermocouple models:
// BARE (no tube), TUBE (the temperature-dependent two-stage tube, SIM_TUBE_TWO_STAGE) and FIXED (the old big-preset sensor:
// 120 s delay + a fixed 60 s first-order tip). The firmware side is the REAL code: the all-zones engine and the bootstrap PI
// (#included sim_autotune_m1.c over the E3j fake executor), pid.c / heater_output.c / the production feed-forward
// (sim_firing_eval.c), tc_lag_comp.c (the executor's actual_c, through sfe_cfg_t.reading_hook), thermal_guard.c (the S4/E3q
// guard mirror inputs) and SaftyFW's safety_guards.c (S1/S2/S3/S8 on the Pico inputs this harness builds).
//
// Env: KILN_TUBE_PART = "all" or a comma list of tau,at,cones,low,lead,faults,s1,g3,g1quick (default, the host-test run: all)
//      KILN_TUBE_CFG = comma list of configuration indices (default all; parts 2-4 borrow the tube-tau-0 gains, so include 1)
//      KILN_TUBE_OD / _WALL / _WIRE / _RHO (tube geometry), KILN_TUBE_BIAS (b0,b1,b2), KILN_TUBE_TRANSPORT, KILN_TUBE_CTOT,
//      KILN_TUBE_NOISE (TC noise, C), KILN_TUBE_AT_TICKS (autotune run cap), KILN_TUBE_AT_RAW=1 (prototype: the engine's
//      snapshot carries the raw reading), KILN_TUBE_G3K (guard 3 context: 1 = production mapping, the default; 0 = wizard-only/no model; part g3 sweeps it),
//      KILN_TUBE_SCHED_ERR=c,h (tau(T) point errors), KILN_TUBE_SCHED_CAP (tau(T) ceiling, s), KILN_TUBE_DUMP=t0,t1,
//      KILN_TUBE_VERBOSE=1 (every trip), KILN_TUBE_COOL_C_PER_H=r (cone schedules: append a programmed cool at r C/h down to 600 C; default 0 =
//      the schedule ends at the hold and the kiln cools freely, heat off), KILN_TUBE_SCHED_LEGACY=1 (the old cone schedule: peak = the chart
//      temperature PLUS a 600 s hold, programmed 500 C/h cool unless COOL is set: over-fires by construction, kept only to reproduce old numbers).
#include <math.h>
#include <io.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "test_common.h"
#include "esp_err.h"

#include "sim_plant.h"
#include "g12_ct_probe.h"
#include "sim_kiln_presets.h"
#include "sim_autotune_fake_exec.h"
#include "../drivers/control/thermal_guard.h"
#include "../drivers/control/tc_lag_comp.h"
#include "../drivers/control/tc_reading_hold.h"
#include "../drivers/control/autotune_boot_pi.h"
#include "../drivers/control/heatwork_estimator.h"
#include "../drivers/control/cone_table.h"
#include "../drivers/control/witness_cone.h"
#include "../drivers/control/profile_executor_weak_release.h"
#include "../drivers/persist/zone_loss_model.h"
#include "../drivers/persist/zones_config_json.h"
#include "../../../SaftyFW/src/safety_guards.h"

#define NZ 3
static float s_kiln_max_c = 1300.0f; /* the owner kiln: zone max_temp_c and (assumed) Pico abs_max_temp_c; a study row may raise it above its plan peak (wt7_row) */
#define KILN_MAX_C s_kiln_max_c
#define TRIP_EV_MAX 512
#define S8_LIMIT 33.3f       /* SaftyFW S8 as the S3 evaluator models it (SFE_S8_LIMIT_C_PER_MIN) */
static bool s_verbose;
static double s_sched_cap = 600.0;
static double s_g4d_t0, s_g4d_t1; /* KILN_G4_DUMP=t0,t1 */
static float s_noise_c = 0.3f; /* TC reading noise (1 sigma, C), the E3Q harness value; KILN_TUBE_NOISE overrides */
/* g4ct pins: the current-sensor class of the weld rows. 0 = the existing paths (KILN_TUBE_CT / s_ct_force, ct_veto hard-wired true); 1 = a live sensor with the executor's per-run latch
 * (g3_on_a: set by measured on-current with the relay on, dropped after GUARD3_VETO_EXPIRE_S = 30 s of relay-on time under the threshold, profile_executor.c guard3_ct_apply);
 * 2 = the same, the sensor reading zero from s_ct_dead_t on; 3 = the sensor reads zero from the start (the latch never sets). Default 0: every existing row is untouched. */
static int s_ct_class;
static double s_ct_dead_t;
static bool s_g4_norelief_off; /* g4below M2 measurement: the executor's g4_no_relief guard input is not fed (the study compares both) */
static bool s_g4only_pin; /* g4ct pins: guard 4 judged alone among the ESP guards and the Pico trips not recorded (as KILN_G4_ONLY / KILN_G4_NOPICO) */
static bool s_ct_force; /* the weld-in-cool rows run with the production CT path both off and on */
static double s_cool_c_h;         /* KILN_TUBE_COOL_C_PER_H: programmed cool after the cone schedule's last hold; 0 = free cool (schedule ends) */
static bool s_sched_legacy;       /* KILN_TUBE_SCHED_LEGACY: the old chart-temperature-plus-600 s-hold schedule */
static int s_margin_mode;   /* KILN_TUBE_MARGIN: 1 = delivered-heat margin, 2 = lag-lead margin (prototypes, tube zones, cold only, faded 600-900 C); 0 = production */
static float s_margin_look_s = 300.0f, s_margin_cap_c = 40.0f; /* KILN_TUBE_MLOOK, KILN_TUBE_MCAP */
static float s_ct_decay_s; /* KILN_TUBE_CTDECAY: the CT keeps reading on-current this long after the relay opens (0 = instant) */
static float s_g3_cold_s; /* KILN_TUBE_G3COLD: prototype cold margin settle for a tube zone (s), faded 600 to 900 C like the rate settle; 0 = production */
static float s_g3k = 1.0f;      /* guard 3 context: 1 (default) = the production mapping (response = dead time / first response, model rate at temperature), 0 = a wizard-only kiln with no model; KILN_TUBE_G3K overrides (LOW-5: the firing parts check guard 3 with the production mapping ON) */
#define CT_ON_A 14.0f           /* a zone's element current when powered (the owner kiln draws 13-15.5 A) */
#define CT_PROTO_S 20.0f        /* prototype CT evidence: current / no current against the zone's own command for this long */

/* ================================================================================================================
 * Plant selection
 * ================================================================================================================ */
static sim_kiln_owner_params_t s_own;
static float s_real_scale = 1.0f; /* tcdreal: thermal-mass multiplier (real cold rate 6-7 C/min against the stock preset) */
static const char *s_stock_name; /* KILN_OWNERREAL_STOCK: run the autotune on a stock preset (estimate study) */
static int s_owner_variant = -1; /* -1 = the stock owner preset; 0/1/2 = owner_real nominal / fast / slow (KILN_TUBE_OWNER=real|real_fast|real_slow) */
static float s_wt_top_ratio = 0.0f; /* weaktop study: > 0 sets the Top zone element power to this fraction of the Mid zone power (own_defaults, so the autotune sees it too) */
static bool s_onezone_force; /* g1quick rows: part_g1quick runs its one-zone plant in the default run through this (KILN_ONEZONE=1 does the same for a whole process) */
static int s_at_ticks_force; /* part_onez_pin only: the autotune of that one short run ends after this many ticks (0 = off) */
static int s_nzs = 3; /* zones of the owner plant of this process: 3, or 1 with KILN_ONEZONE=1 (onezone study, default off: the whole kiln as one zone, sim_kiln_owner_params_t.zones) */
static void own_defaults(sim_owner_tc_t tc)
{
    sim_kiln_owner_params_default(&s_own);
    if (s_owner_variant >= 0) sim_kiln_owner_params_real(&s_own, (sim_owner_real_t)s_owner_variant); /* owner_real rehearsal / KILN_TUBE_OWNER */
    s_own.tc = tc;
    if (getenv("KILN_ONEZONE") || s_onezone_force) s_own.zones = 1;
    s_nzs = s_own.zones == 1 ? 1 : 3;
    if (getenv("KILN_OWNERREAL_TOP15")) s_own.power_w[2] = s_own.power_w[1]; /* top element as strong as the middle one (separates the Top-zone lag) */
    if (s_wt_top_ratio > 0.0f) s_own.power_w[2] = s_wt_top_ratio * s_own.power_w[1];
    if (getenv("KILN_G1AT_TOPRATIO")) s_own.power_w[2] = (float)atof(getenv("KILN_G1AT_TOPRATIO")) * s_own.power_w[1]; /* G1AT study (default off): the Top element at this fraction of the Mid element (stock owner_real 0.855) */
    const char *e;
    if ((e = getenv("KILN_TUBE_OD"))) s_own.tube.tube_od_mm = (float)atof(e);
    if ((e = getenv("KILN_TUBE_WALL"))) s_own.tube.tube_wall_mm = (float)atof(e);
    if ((e = getenv("KILN_TUBE_WIRE"))) s_own.tube.tube_wire_d_mm = (float)atof(e);
    if ((e = getenv("KILN_TUBE_RHO"))) s_own.tube.tube_rho_kg_m3 = (float)atof(e);
    if ((e = getenv("KILN_TUBE_TRANSPORT"))) s_own.transport_s = (float)atof(e);
    if ((e = getenv("KILN_TUBE_CTOT"))) s_own.c_tot_j_per_c = (float)atof(e);
    if ((e = getenv("KILN_TUBE_PWR"))) { const float f = (float)atof(e); for (int zi = 0; zi < SIM_KILN_MAX_ZONES; zi++) s_own.power_w[zi] *= f; } /* G3MARGIN: scale the installed power (0.33 = the real kiln's cold full-power rate) */
    if ((e = getenv("KILN_TUBE_ZOD"))) sscanf(e, "%f,%f,%f", &s_own.tube_od_mm_z[0], &s_own.tube_od_mm_z[1], &s_own.tube_od_mm_z[2]);
    if ((e = getenv("KILN_TUBE_ZWIRE"))) sscanf(e, "%f,%f,%f", &s_own.tube_wire_d_mm_z[0], &s_own.tube_wire_d_mm_z[1], &s_own.tube_wire_d_mm_z[2]); /* per-zone tube wire mm (firstresp: scale the cold first response per zone) */
    if ((e = getenv("KILN_TUBE_BIAS"))) sscanf(e, "%f,%f,%f", &s_own.bias[0], &s_own.bias[1], &s_own.bias[2]);
    if (s_real_scale > 1.0f) s_own.c_tot_j_per_c *= s_real_scale; /* tcdreal: the owner's real kiln heats about 3x slower than the stock preset */
}
static bool tube_preset_by_name(const char *name, sim_kiln_cfg_t *c)
{
    if (!strcmp(name, "owner")) return sim_kiln_preset_owner(&s_own, c);
    return sim_kiln_preset_by_name(name, c);
}
static const char *tc_name(sim_owner_tc_t tc) { return tc == SIM_OWNER_TC_BARE ? "bare" : (tc == SIM_OWNER_TC_TUBE ? "tube" : "fixed60"); }

/* ================================================================================================================
 * Reading hook: the executor's actual_c (offset 0, then tc_lag_comp), plus TC faults that rewrite the reading
 * ================================================================================================================ */
typedef enum { CMP_OFF = 0, CMP_FIXED = 1, CMP_SCHED = 2 } cmp_mode_t;
typedef struct { bool primed; float prev, d1, d2, corr; } sched_st_t;
typedef struct {
    cmp_mode_t mode;
    float tau_s;          /* CMP_FIXED */
    double sch_a, sch_b;  /* CMP_SCHED: 1/tau(T) = a + b T_K^3 (the radiative shape), from two points */
    tc_lag_comp_state_t st[NZ];
    sched_st_t ss[NZ];
    float raw[NZ], lead[NZ];
    int short_zone;       /* TC shorted at the head: this zone reads head_c (-1 none) */
    float head_c;
    /* tcdrop (docs/sim/TC_DROP_STUDY.md): a disturbance of the reading the controller and the guards see, applied in the sensor domain (before the
     * sheath-lag compensation), per zone mask. kind OPEN = invalid (NaN: open circuit / fault bit), STEP = reading lowered by step_c, AMB = reading at
     * ambient, STALE = the last sample held for TCD_STALE_HOLD_S, then invalid (age over MAX31856_CONTROL_MAX_AGE_MS). dur 0 = permanent. */
    long tick;
    float raw_true[NZ], last_q[NZ];   /* the undisturbed reading (what a separate J7 would read); the previous tick's */
    struct { bool on; int kind; long t0, dur, period; float step_c, amb_c; uint8_t zmask; float held[NZ]; } tcd;
    int frz_zone;         /* g12study: blind thermocouple: this zone's reading is frozen at frz_c (+ frz_noise sigma, C) from the injection on (-1 none) */
    float frz_c, frz_noise;
    uint32_t frz_rng;
    long frz_end;         /* frozentc: the freeze ends at this tick (0 = permanent): a 10 s stick that recovers */
} cmp_ctx_t;
enum { TCD_OPEN = 1, TCD_STEP = 2, TCD_AMB = 3, TCD_STALE = 4 };
#define TCD_STALE_HOLD_S 3  /* MAX31856_CONTROL_MAX_AGE_MS 3000: a sample up to 3 s old is still used */
static void cmp_init(cmp_ctx_t *c, cmp_mode_t mode, float tau_s)
{
    memset(c, 0, sizeof(*c));
    c->mode = mode, c->tau_s = tau_s, c->short_zone = -1, c->frz_zone = -1;
}
/* tau(T) through two points (t1, tau1), (t2, tau2) on 1/tau = a + b T_K^3 */
static void cmp_sched_from_points(cmp_ctx_t *c, double t1, double tau1, double t2, double tau2)
{
    double k1 = pow(t1 + 273.15, 3.0), k2 = pow(t2 + 273.15, 3.0);
    c->sch_b = (1.0 / tau2 - 1.0 / tau1) / (k2 - k1);
    c->sch_a = 1.0 / tau1 - c->sch_b * k1;
}
static double cmp_sched_tau(const cmp_ctx_t *c, double t_c)
{
    double tk = t_c + 273.15, inv = c->sch_a + c->sch_b * tk * tk * tk;
    double tau = inv > 0.0 ? 1.0 / inv : 600.0;
    if (tau > s_sched_cap) tau = s_sched_cap; /* KILN_TUBE_SCHED_CAP: the schedule never above this (default 600 s) */
    return tau > 600.0 ? 600.0 : (tau < 0.0 ? 0.0 : tau);
}
static float cmp_hook(void *vc, int z, float q, float dt)
{
    cmp_ctx_t *c = (cmp_ctx_t *)vc;
    if (z == c->short_zone) q = c->head_c;
    if (z == 0) c->tick++;
    c->raw_true[z] = q;
    if (c->tcd.on && ((c->tcd.zmask >> z) & 1u) != 0u && c->tick >= c->tcd.t0 && (c->tcd.period > 0 ? (c->tick - c->tcd.t0) % c->tcd.period < c->tcd.dur : (c->tcd.dur == 0 || c->tick < c->tcd.t0 + c->tcd.dur))) {
        const long age = c->tick - c->tcd.t0;
        switch (c->tcd.kind) {
        case TCD_OPEN: q = NAN; break;
        case TCD_STEP: q -= c->tcd.step_c; break;
        case TCD_AMB: q = c->tcd.amb_c; break;
        case TCD_STALE:
            if (age == 0) c->tcd.held[z] = c->last_q[z];
            q = (age < TCD_STALE_HOLD_S) ? c->tcd.held[z] : NAN;
            break;
        default: break;
        }
    }
    c->last_q[z] = c->raw_true[z];
    if (z == c->frz_zone && !(c->frz_end > 0 && c->tick >= c->frz_end)) {
        float n = 0.0f;
        if (c->frz_noise > 0.0f) { float s = 0.0f; for (int k = 0; k < 6; k++) { c->frz_rng = c->frz_rng * 1664525u + 1013904223u; s += (float)((c->frz_rng >> 8) & 0xFFFFFF) / 16777216.0f; } n = (s - 3.0f) * 1.4142f * c->frz_noise; }
        q = c->frz_c + n;
    }
    c->raw[z] = q;
    c->lead[z] = 0.0f;
    if (c->mode == CMP_FIXED) {
        /* The production path: the reading goes on unchanged; sim_firing_eval compensates the controller's reading through the real
         * tc_lag_comp_step (sfe_cfg_t::tc_cfg_tau_s) and identification sees the measured one. The lead comes from the tick info
         * (guard_trace fills lead[]). */
        return q;
    }
    if (c->mode == CMP_SCHED) {
        /* the production algorithm (two cascaded derivative low-passes, lead = tau * slope, clamp 60 C) with tau taken from
         * the reading every tick and NO reset on a tau change (tc_lag_comp.c resets on any tau change: a schedule needs that removed) */
        sched_st_t *s = &c->ss[z];
        if (!isfinite(q)) { memset(s, 0, sizeof(*s)); return q; }
        if (!s->primed) { s->primed = true, s->prev = q, s->d1 = s->d2 = s->corr = 0.0f; return q; }
        float rate = (q - s->prev) / dt;
        s->prev = q;
        float tau = (float)cmp_sched_tau(c, q), tf = tau * 0.25f;
        if (tf < 5.0f) tf = 5.0f;
        if (tf > 60.0f) tf = 60.0f;
        float a = dt / (tf + dt);
        s->d1 += a * (rate - s->d1);
        s->d2 += a * (s->d1 - s->d2);
        float corr = tau * s->d2;
        if (corr > TC_LAG_COMP_MAX_CORR_C) corr = TC_LAG_COMP_MAX_CORR_C;
        if (corr < -TC_LAG_COMP_MAX_CORR_C) corr = -TC_LAG_COMP_MAX_CORR_C;
        s->corr = corr;
        c->lead[z] = corr;
        return q + corr;
    }
    return q;
}

/* ================================================================================================================
 * Guard trace: the real thermal_guard.c per zone (E3Q mirror inputs) + the real SaftyFW safety_guards.c
 * ================================================================================================================ */
#define NREASON 12
#define NPREASON 17
typedef struct {
    double t;
    int zone, reason;
    bool pico;
    char detail[260];
    float true_c[NZ]; /* kilnmodel 5b: the plant's sensor node of each zone at the event (NaN when the guard context has no plant) */
} trip_ev_t;
typedef struct {
    int nz;
    thermal_guard_state_t gs[NZ];
    thermal_guard_cfg_t gc[NZ];
    float prev_sp[NZ];
    bool have_prev;
    safety_guard_state_t ps;
    safety_guard_cfg_t pc;
    float pico_tau;       /* informational: the Pico runs the same estimator on J7 with the same tau, i.e. the J7 zone's lead */
    float rd[NZ], sp[NZ], dty[NZ]; /* last tick: controller reading, setpoint and PID duty */
    float raw1500[NZ], sp1500;  /* raw reading and setpoint 25 min into the run */
    double duty1500[NZ];        /* summed relay-on seconds over the first 25 min */
    cmp_ctx_t *cmp;
    double last_cmd_on_t;
    /* events */
    int n_ev;
    trip_ev_t ev[TRIP_EV_MAX];
    int esp_by[NREASON], pico_by[NPREASON];
    bool tripped;          /* any trip since arm */
    double first_trip_t;   /* first trip after the fault (or since start) */
    char first_detail[96]; /* its detail text (guard 3: which path made the trip) */
    int first_reason, first_zone;
    bool first_pico;
    double arm_t;          /* events before this time are pre-fault (false) trips */
    /* bring-up first response on the compensated (controller) reading and on raw */
    float first_on_t[NZ], q_on[NZ], q_on_raw[NZ], l_meas[NZ], l_raw[NZ];
    bool on_seen[NZ];
    double t_now;
    /* off-window diagnostics for guard 3: worst rise after heat off (raw), per zone */
    double off_t0[NZ];
    float off_c0[NZ], off_rise_max[NZ], off_rise_at_s[NZ];
    bool off_on[NZ];
    float cross_zone_delta_c, cross_zone_period_s;
    bool g7_off;
    bool thermal_off[NZ];  /* the executor is no longer running this zone: no ESP guard */
    sfe_session_t **sess;  /* truth tracking (NULL inside the m1 bring-up) */
    /* dwell diagnostics: the relay hysteresis h is 3 sigma (robust, first differences) of the zone-mean reading in 10 s
     * samples over the dwell's last 10 min; computed here on the compensated (what the engine sees) and the raw reading */
    double acc_raw, acc_cmp;
    int acc_n, ring_pos, ring_n;
    float ring_raw[60], ring_cmp[60];
    float h_raw, h_cmp;     /* latest value while the engine dwelt */
    /* physical element state (firings only; NULL in the bring-up): the per-zone CT reads current when the element is powered */
    const sim_kiln_state_t *st;
    float elem_frac[NZ];    /* 1 = healthy, 0 = dead element / K4 open */
    /* prototype CT-first evidence, per zone: current while the zone's own relay is commanded off (weld), no current while on (dead) */
    float ct_weld_s[NZ], ct_dead_s[NZ];
    double ct_weld_t, ct_dead_t; /* first time (s) either held CT_PROTO_S after arm_t; < 0 none */
    float g3_settle_used[NZ];
    float margin_latch[NZ]; /* KILN_TUBE_G3COLD: the prototype margin settle latched at the heat-off window start */
    float g3_on_a[NZ], g3_noi_s[NZ]; /* g4ct pins: the executor's CT plausibility latch (s_ct_class 1..3) */
    bool g4_seen[NZ], g4_stretch[NZ], g4_prevon[NZ]; /* g4ct: the executor's run-level proof (ncn_seen_mask) and last-relay-on-stretch bit (g4_stretch_mask) */
    double last_on_t[NZ]; /* last tick this zone relay was on (CT decay model) */
#define HIST_N 1800
    float hq[NZ][HIST_N];
    uint8_t hon[NZ][HIST_N];
    float margin_c[NZ]; /* latched prototype margin, 0 = production */
    g12_ct_t ct12;          /* g12study: the shadow "heat commanded, no current" detector and its CT model */
    /* firings only (M4): the production guard 3 wiring after an accepted autotune result: response time = the identified
     * dead time, full-power rate = the model at the zone temperature (profile_executor.c guard3_*) */
    bool prod_map;
    bool ff_on[NZ];
    float ff_k[NZ], ff_tau[NZ], ff_dead[NZ];
    double cool_t0;         /* the schedule's cool segment began (s); trips after it are cooling trips */
    bool own_lead;          /* the post-schedule loop steps the lead itself (the session has ended: no tick info) */
} gctx_t;
static long s_g1q_trace; /* G1QUICK (default off): KILN_G1Q_TRACE=<s> prints the blind zone's PI terms, ramp lock and guard 1 / 3 conditions every <s> seconds after the injection */
static double s_dump_t0, s_dump_t1;
static int s_ct12_false_tot[G12_NVAR];
static long s_ct12_usable_s, s_ct12_runs;
static struct { double t; int ph; } s_phl[32];
static int s_phl_n, s_phl_last = -99;
static void ph_note(double t, int ph) { if (ph != s_phl_last && s_phl_n < 32) { s_phl[s_phl_n].t = t, s_phl[s_phl_n].ph = ph, s_phl_n++; } s_phl_last = ph; }
static int (*s_phase_fn)(void); /* the engine's all-zones phase (-1 none); set once the engine is included */
static void (*s_bd_fn)(double t_s); /* AT-BUDGETDEAD (test code only): KILN_TUBE_BDTL=t0,t1 prints the weak-or-dead detector's inputs every 30 s inside [t0,t1]; set once the engine is included */
static double s_bd_t0, s_bd_t1;
static void (*s_kp_fn)(double t_s); /* AT-HEADROOM P4-PRE (test code only): KILN_TUBE_KP=1 prints the engine's own per-zone k' values every 5 min; set once the engine is included */
static float s_rl_lead_max;         /* its maximum over the relay phase of this bring-up */
static float robust_h(const float *ring, int pos, int n)
{
    float d[60];
    int m = 0;
    for (int j = 1; j < n; j++) d[m++] = fabsf(ring[(pos + j) % 60] - ring[(pos + j - 1) % 60]);
    for (int a = 1; a < m; a++) { float v = d[a]; int b = a - 1; while (b >= 0 && d[b] > v) { d[b + 1] = d[b]; b--; } d[b + 1] = v; }
    float med = m ? d[m / 2] : 0.0f;
    return 3.0f * med / 0.6745f / 1.41421356f;
}

static gctx_t s_bu_g;                /* forward (tentative): the bring-up guard trace */
static const sfe_result_t *s_bu_res; /* forward (tentative) */
static float mirror_sanity_rate(float target_rate_c_per_s, bool stretch)
{
    if (stretch) return 0.5f;
    float r = fabsf(target_rate_c_per_s) * 60.0f;
    return (r > 0.0f && r < 0.5f) ? r : 0.5f;
}
static float mirror_drift_band(float lock_band_c, bool extend, float lead_c)
{
    float ext = ((lock_band_c > 0.0f) ? lock_band_c : 25.0f) + 5.0f;
    float off = lead_c > 0.0f ? lead_c : 0.0f; /* profile_executor_guard_drift_band_c(): the lead is added to guard 4's band, capped at 30 C */
    if (off > 30.0f) off = 30.0f;
    return ((extend && ext > 25.0f) ? ext : 25.0f) + off;
}
static bool s_g12_env_nogate(void) { static int v = -1; if (v < 0) v = getenv("KILN_G12_NOGATE") ? 1 : 0; return v == 1; } /* env: the whole run with the unmodified guards */
static bool s_g12_nogate = false; /* guard 1/2 duty-at-rail gate off (the unmodified-guard baseline), for the comparison tables only */
/* production passes tc_sheath_tau_s > 0 as "tube declared"; the study declares it for every tube plant (CMP_SCHED rows have no configured tau). KILN_FTC_NOTUBEFLOOR=1 = the pre-change 300 s window, for the before/after tables. */
static bool s_tube_declared = false;
static void gctx_init(gctx_t *g, int nz, cmp_ctx_t *cmp, float pico_tau, const sfe_zone_t *z)
{
    memset(g, 0, sizeof(*g));
    g->nz = nz;
    g->cmp = cmp;
    g->pico_tau = pico_tau;
    g->cross_zone_delta_c = 150.0f, g->cross_zone_period_s = 1800.0f; /* owner 2026-12-18: guard 8 on */
    for (int i = 0; i < nz; i++) {
        thermal_guard_reset(&g->gs[i]);
        g->gc[i].max_temp_c = KILN_MAX_C;
        g->gc[i].climb_window_floor_s = z ? thermal_guard_climb_window_floor_s(z[i].ff_tau_s, z[i].ff_dead_time_s, z[i].ff_enabled, s_tube_declared, 0.0f) : 0.0f;
        g->first_on_t[i] = -1.0f;
        if (z) { g->prod_map = true; g->ff_on[i] = z[i].ff_enabled, g->ff_k[i] = z[i].ff_k_dc, g->ff_tau[i] = z[i].ff_tau_s, g->ff_dead[i] = z[i].ff_dead_time_s; }
    }
    safety_guards_reset(&g->ps);
    g->pc.tc_placement_valid = true;
    g->pc.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
    g->pc.abs_max_temp_c = KILN_MAX_C;
    g->pc.max_rate_c_per_min = S8_LIMIT;
    g->pc.zone_ct_channel[0] = 0, g->pc.zone_ct_channel[1] = 1, g->pc.zone_ct_channel[2] = 2;
    g->pc.zone_ct_channel_valid = true;
    g->last_cmd_on_t = -1e9;
    g->first_trip_t = -1.0;
    g->ct_weld_t = g->ct_dead_t = -1.0;
    g12_ct_init(&g->ct12, 7u, 3.0f, 3.0f);
    g->cool_t0 = 1e18;
    for (int i = 0; i < NZ; i++) g->last_on_t[i] = -1e9;
    for (int i = 0; i < NZ; i++) g->elem_frac[i] = 1.0f;
}
/* ----------------------------------------------------------------------------------------------------------------
 * tcdrop policy emulation. sim_firing_eval's fake executor has no sensor-invalid path, so the production reaction to a dead zone
 * thermocouple is emulated here from the real constants (profile_executor_ridethru.c, profile_executor.c, thermal_guard.c):
 *  - the reading is invalid (NaN): the zone's PID does not run and its duty is 0, the ramp lock is held (!sensor_ok), guard 6 counts consecutive
 *    invalid ticks (the REAL thermal_guard.c, in the mirror) and trips SENSOR_INVALID on the SENSOR_FAULT_DEBOUNCE_TICKS-th (3);
 *  - that trip: a J7 zone or a zone with no other working thermocouple faults the whole run (escalate_guard_trip GLOBAL: K4 opens); any other zone
 *    enters ride-through (ridethru_try_enter): duty = nearest working neighbour's commanded duty x model ratio (0.5..1.5), own guards off;
 *  - recovery (ridethru_recovery_tick): 30 s of valid readings (RT_RECOVER_DEBOUNCE_S), then a bumpless PID re-seed at the last ride-through duty and
 *    fresh guard windows; more than RT_MAX_FAULTS (3) entries latch the zone in ride-through for the rest of the run;
 *  - an invalid streak shorter than 3 ticks only re-bases the PID derivative when the reading returns (pid_sensor_outage).
 * Not emulated: nothing else; every other guard and the Pico are the real code through the mirror. */
typedef struct {
    bool active;
    bool rt[NZ], rt_seen[NZ];
    int rt_faults[NZ];
    float rt_recover_s[NZ], rt_last_duty[NZ];
    bool was_inv[NZ];
    int rt_entries, rt_exits;
    double first_rt_t;     /* first ride-through entry (s), < 0 none */
    bool one_zone;         /* the one-zone kiln: the Pico's J7 is a separate thermocouple in the same chamber, not the zone's */
    gctx_t *g;
} tcd_pol_t;
static tcd_pol_t s_tcd;
static bool s_tcd_one_zone;
static bool tcd_on_sensor_invalid(gctx_t *g, double t, int zone);

static bool g_m1_stop_now; /* tentative: defined in sim_autotune_m1.c (REAL guard mode) */
static void gctx_event(gctx_t *g, double t, int zone, int reason, bool pico, const char *detail)
{
    if (pico) { if (reason >= 0 && reason < NPREASON) g->pico_by[reason]++; }
    else if (reason >= 0 && reason < NREASON) g->esp_by[reason]++;
    if (g->n_ev < TRIP_EV_MAX) {
        trip_ev_t *e = &g->ev[g->n_ev++];
        e->t = t, e->zone = zone, e->reason = reason, e->pico = pico;
        {
            sim_kiln_state_t *gps = NULL;
            sim_kiln_cfg_t *gpc = NULL;
            const bool gap = !g->st && fx_gap_plant(&gps, &gpc); /* the autotune's relay phase runs on the harness-owned copy of the plant */
            for (int q = 0; q < NZ; q++) e->true_c[q] = g->st ? sim_kiln_true_section_c(g->st, q) : (gap ? sim_kiln_true_section_c(gps, q) : fx_true_sensor_c(q));
        }
        snprintf(e->detail, sizeof(e->detail), "%s", detail);
    }
    if (s_tcd.active && !pico && reason == (int)THERMAL_GUARD_TRIP_SENSOR_INVALID && t >= g->arm_t && tcd_on_sensor_invalid(g, t, zone)) {
        if (g->n_ev > 0) snprintf(g->ev[g->n_ev - 1].detail, sizeof(g->ev[g->n_ev - 1].detail), "ride-through entered (guard 6)");
        return; /* a ride-through entry is not a firing fault */
    }
    if (getenv("KILN_TUBE_REAL_STOP") && g == &s_bu_g && t >= g->arm_t) g_m1_stop_now = true; /* REAL guard mode (default off): the bring-up / autotune ends at the first guard event */
    if (t >= g->arm_t && !g->tripped) {
        g->tripped = true, g->first_trip_t = t, g->first_reason = reason, g->first_zone = zone, g->first_pico = pico, snprintf(g->first_detail, sizeof(g->first_detail), "%s", detail);
    }
    if (s_verbose) printf("    TRIP t=%.0f s %s zone %d reason %d (engine phase %d): %s\n", t, pico ? "PICO" : "ESP", zone, reason, s_phase_fn ? s_phase_fn() : -1, detail);
}
/* G12 round 2 plateau study: KILN_G12_DUMP=1 prints 5 minute bins (all zones: controller reading, true sensor node, mean duty, effective setpoint, schedule flags) for the firing that part_blind_tc marks (mode 1: 12600..19800 s of the first real-rate tube row; mode 2: the 5 minute bins after the injection of the frozen ramp row) */
static int s_dump_mode;
static void dump_bins(gctx_t *g, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES], const float duty[SFE_MAX_ZONES])
{
    static double a_rd[NZ], a_s[NZ], a_du[NZ], a_sp[NZ];
    static int n;
    if (s_dump_mode == 0 || g->st == NULL) return;
    const sfe_tick_info_t *ti = sfe_tick_info();
    for (int i = 0; i < NZ; i++) { a_rd[i] += rd[i]; a_s[i] += g->st->zone[i].sensor_node_c; a_du[i] += duty[i]; a_sp[i] += sp[i]; }
    n++;
    if (n < 300) return;
    bool show = s_dump_mode == 1 ? (t_s >= 12600.0f && t_s <= 19800.0f) : (g->arm_t < 1e17 && t_s - g->arm_t <= 3600.0);
    if (show) {
        printf("DUMP%d t=%5.0f lock=%d stretch=%d arrwait=%d dwell=%d |", s_dump_mode, t_s, ti->ramp_lock_held, ti->stretched, ti->arrival_waiting, ti->dwelling);
        for (int i = 0; i < NZ; i++) printf(" z%d rd %.1f S %.1f du %.2f sp %.1f |", i, a_rd[i] / n, a_s[i] / n, a_du[i] / n, a_sp[i] / n);
        printf("\n");
    }
    for (int i = 0; i < NZ; i++) a_rd[i] = a_s[i] = a_du[i] = a_sp[i] = 0.0;
    n = 0;
}
#include "ftc_study.h"
static void guard_trace(void *vctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd_in[SFE_MAX_ZONES], const float duty[SFE_MAX_ZONES],
                        const bool relay[SFE_MAX_ZONES])
{
    gctx_t *g = (gctx_t *)vctx;
    const sfe_tick_info_t *ti = sfe_tick_info();
    /* rd = the controller reading (what the study scores as "controller reading"): in the production-path mode the trace carries the measured
     * reading and the lead comes from the tick info, so the controller reading is their sum, as profile_executor's actual_c is. */
    float rd[SFE_MAX_ZONES];
    for (int i = 0; i < SFE_MAX_ZONES; i++) rd[i] = rd_in[i];
    if (g->cmp && g->cmp->mode == CMP_FIXED && ti->meas_valid && !g->own_lead) {
        for (int i = 0; i < g->nz; i++) {
            g->cmp->lead[i] = ti->lead_c[i];
            g->cmp->raw[i] = ti->meas_c[i];
            rd[i] = ti->meas_c[i] + ti->lead_c[i];
        }
    }
    if (g == &s_bu_g) { s_bu_res = fx_result(); if (s_phase_fn) ph_note(t_s, s_phase_fn()); }
    g->t_now = t_s;
    for (int i = 0; i < g->nz; i++) g->rd[i] = rd[i], g->sp[i] = sp[i], g->dty[i] = duty[i];
    dump_bins(g, t_s, sp, rd, duty);
    float raw[NZ];
    if (fabsf(t_s - 1500.0f) < 0.5f) { for (int i = 0; i < g->nz; i++) g->raw1500[i] = g->cmp ? g->cmp->raw[i] : rd[i]; g->sp1500 = sp[0]; }
    bool any_cmd = false, any_on = false;
    for (int i = 0; i < g->nz; i++) {
        raw[i] = g->cmp ? g->cmp->raw[i] : rd[i];
        g->hq[i][(long)t_s % HIST_N] = raw[i];
        g->hon[i][(long)t_s % HIST_N] = relay[i] ? 1 : 0;
        if (duty[i] > 0.0f) any_cmd = true;
        if (t_s <= 1500.0f && relay[i]) g->duty1500[i] += 1.0;
        if (relay[i]) any_on = true;
        /* first response (production definition: own first relay-on to the first 1 C rise of the reading) */
        if (relay[i] && g->first_on_t[i] < 0.0f) { g->first_on_t[i] = t_s, g->q_on[i] = rd[i], g->q_on_raw[i] = raw[i]; }
        if (g->first_on_t[i] >= 0.0f && g->l_meas[i] == 0.0f && rd[i] >= g->q_on[i] + 1.0f) g->l_meas[i] = t_s - g->first_on_t[i];
        if (g->first_on_t[i] >= 0.0f && g->l_raw[i] == 0.0f && raw[i] >= g->q_on_raw[i] + 1.0f) g->l_raw[i] = t_s - g->first_on_t[i];
        /* rise of the raw reading after heat off (commanded duty 0), the guard 3 shape */
        if (duty[i] * 60.0f < 10.0f) { /* commanded off or held off (under the minimum on-time): the guard 3 arming condition */
            if (!g->off_on[i]) { g->off_on[i] = true, g->off_t0[i] = t_s, g->off_c0[i] = raw[i]; }
            float r = raw[i] - g->off_c0[i];
            if (r > g->off_rise_max[i]) { g->off_rise_max[i] = r; g->off_rise_at_s[i] = (float)(t_s - g->off_t0[i]); }
        } else g->off_on[i] = false;
    }
    if (any_cmd) g->last_cmd_on_t = t_s;
    if (g != &s_bu_g) ftc_tick(g, (double)t_s, sp, raw, rd, duty);
    if (s_dump_t1 > s_dump_t0 && t_s >= s_dump_t0 && t_s <= s_dump_t1 && ((long)t_s % 10) == 0) /* KILN_TUBE_DUMP=t0,t1 */
        printf("    dump t=%.0f sp %.1f | raw %.1f %.1f %.1f | lead %.1f %.1f %.1f | rd %.1f %.1f %.1f | duty %.2f %.2f %.2f | S %.1f %.1f %.1f\n", t_s, sp[1], raw[0], raw[1], raw[2],
               g->cmp ? g->cmp->lead[0] : 0.0f, g->cmp ? g->cmp->lead[1] : 0.0f, g->cmp ? g->cmp->lead[2] : 0.0f, rd[0], rd[1], rd[2], duty[0], duty[1], duty[2],
               g->st ? g->st->zone[0].sensor_node_c : NAN, g->st ? g->st->zone[1].sensor_node_c : NAN, g->st ? g->st->zone[2].sensor_node_c : NAN);
    { /* ATC6 timeline (test code only): KILN_TUBE_TL=1 prints every 30 s: phase, setpoint, reading, raw, true sensor node and the commanded duty of each zone */
        static int s_tl = -1;
        if (s_tl < 0) s_tl = getenv("KILN_TUBE_TL") != NULL;
        if (s_tl && ((long)t_s % 30) == 0)
            printf("    TL t=%.0f ph %d sp %.1f | rd %.2f %.2f %.2f | raw %.2f %.2f %.2f | duty %.3f %.3f %.3f | S %.1f %.1f %.1f\n", t_s, s_phase_fn ? s_phase_fn() : -1, sp[1], rd[0], rd[1], rd[2], raw[0], raw[1], raw[2],
                   duty[0], duty[1], duty[2], g->st ? g->st->zone[0].sensor_node_c : NAN, g->st ? g->st->zone[1].sensor_node_c : NAN, g->st ? g->st->zone[2].sensor_node_c : NAN);
    }
    if (s_kp_fn && ((long)t_s % 300) == 0) s_kp_fn((double)t_s);
    if (s_bd_fn && t_s >= s_bd_t0 && t_s <= s_bd_t1 && ((long)t_s % 30) == 0) s_bd_fn((double)t_s);
    if (s_phase_fn && s_phase_fn() == 4 /* AZ_P_DWELL */) {
        double mr = 0.0, mc = 0.0;
        for (int i = 0; i < g->nz; i++) mr += raw[i], mc += rd[i];
        g->acc_raw += mr / g->nz, g->acc_cmp += mc / g->nz;
        if (++g->acc_n == 10) {
            g->ring_raw[g->ring_pos] = (float)(g->acc_raw / 10.0), g->ring_cmp[g->ring_pos] = (float)(g->acc_cmp / 10.0);
            g->ring_pos = (g->ring_pos + 1) % 60;
            if (g->ring_n < 60) g->ring_n++;
            g->acc_raw = g->acc_cmp = 0.0, g->acc_n = 0;
            if (g->ring_n == 60) g->h_raw = robust_h(g->ring_raw, g->ring_pos, 60), g->h_cmp = robust_h(g->ring_cmp, g->ring_pos, 60);
        }
    }
    /* ESP thermal guards */
    for (int i = 0; i < g->nz; i++) {
        if (g->thermal_off[i]) continue;
        const float rate_cpm = g->have_prev ? fabsf(sp[i] - g->prev_sp[i]) * 60.0f : 0.0f;
        thermal_guard_cfg_t c = g->gc[i];
        if (s_margin_mode > 0) {
            if (g->off_on[i] && g->off_t0[i] == t_s) {
                g->margin_c[i] = 0.0f;
                const long k = (long)t_s;
                long L = (long)s_margin_look_s;
                if (L > k) L = k;
                if (L > HIST_N - 2) L = HIST_N - 2;
                if (L >= 30 && g->prod_map && s_g3k > 0.0f && g->ff_on[i] && g->ff_k[i] > 0.0f && g->ff_tau[i] > 0.0f) {
                    float on_s = 0.0f;
                    for (long j = 1; j <= L; j++) on_s += g->hon[i][(k - j) % HIST_N];
                    const float q0 = g->hq[i][(k - L) % HIST_N];
                    float head = g->ff_k[i] - (raw[i] - 20.0f);
                    if (!(head > 0.05f * g->ff_k[i])) head = 0.05f * g->ff_k[i];
                    const float rate_cs = head / g->ff_tau[i]; /* full-power rise rate at this temperature, C/s */
                    float extra = 0.0f;
                    if (s_margin_mode == 1) {
                        const float seen = raw[i] - q0;
                        extra = rate_cs * on_s - (seen > 0.0f ? seen : 0.0f);
                    } else if (g->cmp && g->cmp->mode == CMP_SCHED) {
                        { const double tk = (double)raw[i] + 273.15, inv = g->cmp->sch_a + g->cmp->sch_b * tk * tk * tk; double tu = inv > 0.0 ? 1.0 / inv : 600.0; if (tu > 600.0) tu = 600.0; extra = (float)tu * rate_cs * (on_s / (float)L); }
                    }
                    if (extra < 0.0f) extra = 0.0f;
                    if (extra > s_margin_cap_c) extra = s_margin_cap_c;
                    float w = (900.0f - raw[i]) / 300.0f;
                    w = !(w > 0.0f) ? 0.0f : (w > 1.0f ? 1.0f : w);
                    g->margin_c[i] = 20.0f + extra * w;
                }
            }
            if (g->margin_c[i] > 0.0f) c.runaway_margin_c = g->margin_c[i];
            if (g->margin_c[i] > 0.0f && g->off_on[i] && (raw[i] - g->off_c0[i]) < g->margin_c[i]) c.runaway_rate_c_per_min = 1.0e6f; /* prototype: the rate path also waits for the extended margin */
        }
        if (s_g3_cold_s > 0.0f) {
            if (g->off_on[i] && g->off_t0[i] == t_s) {
                float w = (900.0f - raw[i]) / 300.0f;
                w = !(w > 0.0f) ? 0.0f : (w > 1.0f ? 1.0f : w);
                g->margin_latch[i] = 120.0f + (s_g3_cold_s - 120.0f) * w;
            }
            if (g->margin_latch[i] > 0.0f) c.off_settle_s = g->margin_latch[i];
        }
        if (ti->valid) {
            c.sanity_rate_c_per_min = mirror_sanity_rate(ti->stretched ? ti->stretch_rate_c_per_s : rate_cpm / 60.0f, ti->stretched);
            c.drift_hysteresis_c = mirror_drift_band(ti->lock_band_c, ti->ramp_lock_held || ti->arrival_waiting, g->cmp ? g->cmp->lead[i] : 0.0f);
            c.drift_below_hysteresis_c = ti->drift_below_c[i]; /* production: a released weak zone gets lock band + 20 C + lead below its setpoint (exec_guard_wire) */
        } else {
            c.sanity_rate_c_per_min = (rate_cpm > 0.0f && rate_cpm < 0.5f) ? rate_cpm : 0.5f;
            c.drift_hysteresis_c = mirror_drift_band(0.0f, false, g->cmp ? g->cmp->lead[i] : 0.0f);
        }
        c.cross_zone_max_delta_c = g->cross_zone_delta_c, c.cross_zone_period_s = g->cross_zone_period_s;
        if (s_g4only_pin || getenv("KILN_G4_ONLY")) { c.runaway_margin_c = 1.0e9f; c.runaway_rate_c_per_min = 1.0e9f; c.cross_zone_max_delta_c = 0.0f; } /* g4drift: guard 4 judged alone among the ESP guards (3 and 8 masked; the Pico guards stay) */
        /* g3lag: the PRODUCTION guard 3 (thermal_guard.c) gets the zone's measured first response as response_time_s
         * (s_g3k > 0 = "on"; 0 = response unknown -> its 300 s default). The old prototype formula is gone. */
        float resp_s = (s_g3k > 0.0f && g->l_meas[i] > 0.0f) ? g->l_meas[i] : 0.0f;
        float full_rate = 0.0f;
        if (g->prod_map && s_g3k > 0.0f) { /* (s_g3k = 0: a wizard-only kiln, no model) an accepted result: the executor feeds the identified dead time and the model's rate at this temperature */
            resp_s = g->ff_on[i] ? g->ff_dead[i] : 0.0f;
            if (g->ff_on[i] && g->ff_tau[i] > 0.0f && g->ff_k[i] > 0.0f) {
                float head = g->ff_k[i] - (raw[i] - 20.0f);
                if (!(head > 0.05f * g->ff_k[i])) head = 0.05f * g->ff_k[i];
                full_rate = 60.0f * head / g->ff_tau[i];
            }
        }
        g->g3_settle_used[i] = fminf(900.0f, fmaxf(300.0f, 2.0f * resp_s));
        if (g->g7_off) c.frozen_window_s = 1.0e9f;
        thermal_guard_input_t in;
        memset(&in, 0, sizeof(in));
        bool pok[NZ];
        for (int k = 0; k < g->nz; k++) pok[k] = isfinite(raw[k]) && !(s_tcd.active && s_tcd.rt[k]); /* peer_ok = valid && !rt_active, profile_executor.c */
        in.sensor_ok = isfinite(raw[i]), in.measurement_c = raw[i], in.setpoint_c = sp[i], in.commanded_duty = duty[i], in.dt_s = 1.0f;
        in.duty_rail = (s_g12_nogate || s_g12_env_nogate()) ? duty[i] : 0.0f; /* g12study: s_g12_nogate reproduces the guards as they were before the duty-at-rail gate (every tick at its own rail) */
        in.lead_c = g->cmp ? g->cmp->lead[i] : 0.0f;
        if (g->st && i < NZ && g->ff_on[i] && !sfe_g1q_off()) in.model_hold_duty = sfe_probe_ff_hold(i); /* G1QUICK-M4: the executor feeds its model hold duty (only with a stored model); KILN_G1Q_OFF=1 (default off) feeds none = the dev behaviour */
        if (g->st && i < NZ) { if (g->gs[i].g1_probe) in.g1_pid_duty = fmaxf(sfe_probe_pid_duty(i), 0.001f); /* round 7 (M3): the PID duty beside the forced rail, as exec_g1_probe_inputs() feeds it */
        in.g1_held_by_peer = sfe_probe_held_by_peer(i); } /* round 7: another zone holds the schedule */
        in.g1_probe_ok = g->st && !sfe_g1q_off(); /* G1QUICK-M4 round 3: the executor allows a probe on a running firing; KILN_G1Q_OFF=1 = dev behaviour */
        in.response_time_s = resp_s;
        in.full_power_rate_c_per_min = full_rate;
        /* mirror: ambient fixed at 20 C and the run-start tau (the executor uses s_exec.ambient_c and the zone's refreshed tau at the setpoint); no model = the slowest assumed tau */
        in.natural_cool_rate_c_per_min = thermal_guard_natural_cool_rate(raw[i], 20.0f, (g->ff_on[i] && g->ff_k[i] > 0.0f) ? g->ff_tau[i] : 0.0f);
        {
            float dsum = 0.0f;
            for (int k = 0; k < g->nz; k++) if (k != i) dsum += duty[k];
            in.other_zones_duty = g->nz > 1 ? dsum / (float)(g->nz - 1) : 0.0f;
            if (s_ct_class != 0) { /* g4ct pins: the production CT path with the executor's per-run latch (guard3_ct_apply) */
                const bool welded_i = g->st && g->st->fault[i] == SIM_ZONE_FAULT_RELAY_WELDED;
                if (relay[i]) g->last_on_t[i] = t_s;
                const bool dead = s_ct_class == 3 || (s_ct_class == 2 && t_s >= s_ct_dead_t);
                const float cur = dead ? 0.0f : ((relay[i] || welded_i || (t_s - g->last_on_t[i]) < (double)s_ct_decay_s) ? CT_ON_A : 0.0f) * g->elem_frac[i];
                if (relay[i]) {
                    if (cur >= 3.0f) { if (cur > g->g3_on_a[i]) g->g3_on_a[i] = cur; g->g3_noi_s[i] = 0.0f; }
                    else if ((g->g3_noi_s[i] += 1.0f) >= 30.0f) g->g3_on_a[i] = 0.0f, g->g3_noi_s[i] = 0.0f;
                }
                if (relay[i]) {
                    if (!g->g4_prevon[i]) g->g4_stretch[i] = false;
                    if (cur >= 3.0f) g->g4_stretch[i] = g->g4_seen[i] = true;
                }
                g->g4_prevon[i] = relay[i];
                in.ct_live_run = g->g4_seen[i];
                in.ct_live_stretch = g->g4_stretch[i];
                in.ct_evidence = true;
                in.ct_veto = g->g3_on_a[i] >= 3.0f;
                in.ct_current_a = cur;
                in.ct_weld_threshold_a = 3.0f;
            } else
            if (getenv("KILN_TUBE_CT") || s_ct_force) { /* production CT path: current vs the zone's own command, 3 A presence floor */
                const bool welded_i = g->st && g->st->fault[i] == SIM_ZONE_FAULT_RELAY_WELDED;
                in.ct_evidence = true;
                in.ct_veto = true; /* a healthy CT has read on-current with the relay on earlier in the run (executor M1 latch) */
                in.ct_live_run = in.ct_live_stretch = true; /* and in its last relay-on stretch */
                if (relay[i]) g->last_on_t[i] = t_s;
                in.ct_current_a = ((relay[i] || (welded_i && !getenv("KILN_TUBE_CTSTUCK")) || (t_s - g->last_on_t[i]) < (double)s_ct_decay_s) ? CT_ON_A : 0.0f) * g->elem_frac[i];
                in.ct_weld_threshold_a = 3.0f;
            }
        }
        in.relay_held_off = duty[i] > 0.0f && duty[i] * 60.0f < 10.0f; /* under the 10 s minimum on-time of a 60 s window */
        in.peer_c = raw, in.peer_ok = pok, in.peer_count = (uint8_t)g->nz, in.peer_index_self = (uint8_t)i;
        { /* ATHIGH (docs/sim/ATHIGH_STUDY.md), default off: KILN_ATHIGH_RELIEF=1 (with KILN_TUBE_CT=1) gives this mirror the executor's guard 1 current-relief inputs: the 1.5 A absolute CT floor (the executor's max(i_present, 1.5 A)) and every channel's own setpoint for the peer-over-setpoint gate. Without it the relief is inert here (G1SLOW_STUDY.md section 13). */
            static int athigh_relief = -1;
            if (athigh_relief < 0) athigh_relief = getenv("KILN_ATHIGH_RELIEF") ? 1 : 0;
            if (athigh_relief) in.ct_g4_threshold_a = 1.5f, in.peer_setpoint_c = sp;
        }
        if (ti->valid) {
            in.finish_short = ti->finish_short[i], in.g1_defer = ti->g1_defer[i], in.g2_ramp_defer = !ti->dwelling;
            in.g4_no_relief = ti->g4_no_relief[i] && !s_g4_norelief_off;
            in.slow_climb_ok = ti->ramp_lock_held || ti->stretched || ti->arrival_waiting;
        }
        const bool g1q_tripped = thermal_guard_tick(&g->gs[i], &c, &in);
        if (i < SFE_MAX_ZONES) g_sfe_probe[i] = !g1q_tripped && g->gs[i].g1_probe; /* G1QUICK-M4: the executor commands a probed zone at its rail */
        if (g1q_tripped) {
            if (s_verbose) printf("    (zone %d at the trip: raw %.1f C, lead %.1f C, setpoint %.1f C, drift raw-setpoint %+.1f C, guard 4 band %.1f C, cool segment began %s%.0f s)\n", i, (double)raw[i], (double)in.lead_c, (double)sp[i], (double)(raw[i] - sp[i]), (double)c.drift_hysteresis_c, g->cool_t0 < 1e17 ? "at " : "not yet: ", g->cool_t0 < 1e17 ? g->cool_t0 : 0.0);
            { /* weaktop: the guard's own state at the trip, appended to the event text (docs/sim/WEAKTOP_STUDY.md 8.7) */
                char det[260];
                const thermal_guard_state_t *gq = &g->gs[i];
                snprintf(det, sizeof det, "%s | rd %.1f sp %.1f duty %.2f; window %.0f s avg duty %.2f min duty %.2f rise %.2f; slow_climb_ok %d g1_defer %d finish_short %d", gq->detail, (double)raw[i], (double)sp[i], (double)duty[i], (double)gq->progress_window_elapsed_s,
                         gq->progress_window_elapsed_s > 0.0f ? (double)(gq->progress_window_duty_s / gq->progress_window_elapsed_s) : 0.0, (double)gq->progress_window_min_duty, (double)(raw[i] - gq->progress_window_start_c), (int)in.slow_climb_ok, (int)in.g1_defer, (int)in.finish_short);
                gctx_event(g, t_s, i, (int)g->gs[i].reason, false, det);
            }
            thermal_guard_clear(&g->gs[i]); /* count mode: keep evaluating */
        }
        if (s_g1q_trace > 0 && i == 0 && g->st && g->arm_t < 1e17 && t_s >= g->arm_t && (long)(t_s - g->arm_t) % s_g1q_trace == 0) { /* G1QUICK: zone 0 (the blind zone) every s_g1q_trace s after the injection */
            sfe_probe_t pr;
            sfe_probe(&pr);
            const thermal_guard_state_t *gq = &g->gs[0];
            const float el = gq->progress_window_elapsed_s, band = c.progress_band_c > 0.0f ? c.progress_band_c : 3.0f;
            printf("G1Q t+%5.0f sp %.1f rd %.1f S %.1f err %.1f lock %d(mask %x) | P %.3f I %.3f FF %.3f hold %.3f integ %.1f ki %.2e du %.3f | g1: win %.0f/%.0f s avgduty %.2f (rail>=%.2f %s) mind %.2f rise %.2f climbing %d(err>%.0f) defer %d fshort %d | g3: off_active %d off_el %.0f | trip %d\n",
                   t_s - g->arm_t, (double)sp[0], (double)raw[0], (double)g->st->zone[0].sensor_node_c, (double)(sp[0] - raw[0]), (int)ti->ramp_lock_held, (unsigned)pr.lag_mask, (double)pr.pid_p[0], (double)pr.pid_i[0], (double)pr.pid_ff[0], (double)pr.ff_hold[0],
                   (double)pr.pid_integral[0], (double)pr.pid_ki[0], (double)duty[0], (double)el, (double)c.progress_window_s, el > 0.0f ? (double)(gq->progress_window_duty_s / el) : 0.0, (double)THERMAL_GUARD_G12_AT_RAIL_FRAC,
                   (el > 0.0f && gq->progress_window_duty_s >= THERMAL_GUARD_G12_AT_RAIL_FRAC * el) ? "YES" : "no", (double)gq->progress_window_min_duty, (double)(raw[0] - gq->progress_window_start_c), (int)((sp[0] - raw[0]) > band), (double)band,
                   (int)in.g1_defer, (int)in.finish_short, (int)gq->off_window_active, (double)gq->off_window_elapsed_s, (int)(gq->reason != 0));
        }
        g->prev_sp[i] = sp[i];
    }
    if (s_g4d_t1 > s_g4d_t0 && g->st) { /* g4drift: 60 s means per zone in [t0,t1] (KILN_G4_DUMP=t0,t1): setpoint, raw reading, compensated reading, element E, sensor node S, duty, guard 4 clock */
        static double q[NZ][6]; static int qn;
        for (int i = 0; i < g->nz; i++) { q[i][0] += sp[i]; q[i][1] += raw[i]; q[i][2] += rd[i]; q[i][3] += g->st->zone[i].element_c; q[i][4] += g->st->zone[i].sensor_node_c; q[i][5] += duty[i]; }
        if (++qn == 60) {
            if (t_s >= s_g4d_t0 && t_s <= s_g4d_t1) {
                printf("G4D t=%5.0f", t_s);
                for (int i = 0; i < g->nz; i++) printf(" | z%d sp %.1f raw %.1f cmp %.1f E %.1f S %.1f du %.2f g4 %.0f%s", i, q[i][0] / 60, q[i][1] / 60, q[i][2] / 60, q[i][3] / 60, q[i][4] / 60, q[i][5] / 60, (double)g->gs[i].at_setpoint_elapsed_s, g->gs[i].cool_active ? "c" : "");
                printf("\n");
            }
            memset(q, 0, sizeof(q)); qn = 0;
        }
    }
    g->have_prev = true;
    { /* g12study: one second of the CT model and the shadow detector (K4 closed until the first trip opens it) */
        bool rl[G12_NZ] = {false};
        for (int i = 0; i < g->nz && i < G12_NZ; i++) rl[i] = relay[i];
        g12_ct_step(&g->ct12, (double)t_s, g->nz, rl, g->elem_frac, !g->tripped);
    }
    /* Pico: own TC = J7 = the middle zone's TC (raw), its own sheath lead; zones 0/2 over the link */
    safety_guard_input_t pi;
    memset(&pi, 0, sizeof(pi));
    const int j7 = g->nz >= 2 ? 1 : 0;
    float j7c = raw[j7];
    if (s_tcd.active && s_tcd.one_zone && g->cmp) j7c = g->cmp->raw_true[0]; /* the one-zone kiln: J7 is its own thermocouple, not disturbed */
    pi.tc_valid = isfinite(j7c), pi.tc_c = j7c, pi.tc_lead_c = g->cmp ? g->cmp->lead[j7] : 0.0f, pi.cj_c = 30.0f;
    if (s_tcd.active) {
        if (g->nz > 1) pi.s2_only_zone_count = 1u; /* owner kiln: J7 is also zone Mid, so a J7 failure has no other sensor for that zone (MED-1: no tolerance) */
        if (!pi.tc_valid && g->cmp && g->cmp->tcd.kind == TCD_OPEN) pi.fault_bits = SAFETY_THERMO_FAULT_OPEN; /* an open circuit sets the OPEN bit; a stale sample sets none */
    }
    pi.heat_commanded = any_on;
    pi.context_valid = true;
    if (s_tcd.active && getenv("KILN_TUBE_J7RIDE")) pi.proof_capable = true; /* j7ride: the counter proof; zone_proven_count is set below from the working forwarded zones */
    pi.zone_count = (uint8_t)g->nz;
    float spmax = -1e9f, hot = -1e9f, near = NAN;
    int nwork = 0;
    for (int i = 0; i < g->nz; i++) {
        if (sp[i] > spmax) spmax = sp[i];
        if (i == j7 && g->nz > 1) continue;
        pi.zone_ok[i] = isfinite(raw[i]);
        pi.zone_c[i] = raw[i];
        if (pi.zone_ok[i]) { nwork++; if (raw[i] > hot) hot = raw[i]; if (!isfinite(near) || fabsf(raw[i] - j7c) < fabsf(near - j7c)) near = raw[i]; }
    }
    pi.max_zone_setpoint_c = spmax;
    pi.nearest_zone_measured_c = isfinite(near) ? near : j7c;
    pi.zone_hot_max_c = nwork ? hot : NAN;
    pi.zone_working_count = (uint8_t)nwork;
    if (pi.proof_capable) pi.zone_proven_count = (uint8_t)nwork; /* every forwarded zone with a reading is taken as proven live (the sim has no counter or stuck value) */
    pi.relay_commanded_recently = (t_s - g->last_cmd_on_t) < 150.0;
    pi.relay_commanded_continuously = any_cmd;
    pi.current_sensing_commissioned = true;
    pi.link_up = true;
    bool any_cur = false;
    for (int i = 0; i < g->nz; i++) {
        const bool welded = g->st && g->st->fault[i] == SIM_ZONE_FAULT_RELAY_WELDED;
        const float amps = ((relay[i] || welded) ? CT_ON_A : 0.0f) * g->elem_frac[i];
        if (amps > 2.0f) any_cur = true;
        /* prototype CT evidence against the zone's own command (the ESP knows both): t >= arm_t only */
        if (g->st && t_s >= g->arm_t) {
            g->ct_weld_s[i] = (amps > 2.0f && !relay[i]) ? g->ct_weld_s[i] + 1.0f : 0.0f;
            g->ct_dead_s[i] = (amps <= 2.0f && relay[i]) ? g->ct_dead_s[i] + 1.0f : 0.0f;
            if (g->ct_weld_t < 0.0 && g->ct_weld_s[i] >= CT_PROTO_S) g->ct_weld_t = t_s;
            if (g->ct_dead_t < 0.0 && g->ct_dead_s[i] >= CT_PROTO_S) g->ct_dead_t = t_s;
        }
        pi.amps[i] = amps, pi.amps_valid[i] = true;
        pi.relay_commanded_now_for_ct[i] = duty[i] > 0.0f, pi.relay_commanded_now_for_zone[i] = duty[i] > 0.0f;
    }
    pi.any_current_present = g->st ? any_cur : any_on;
    pi.dt_s = 1.0f;
    if (safety_guards_tick(&g->ps, &g->pc, &pi) && !s_g4only_pin && !getenv("KILN_G4_NOPICO")) { /* KILN_G4_NOPICO=1 (g4drift): the Pico trips are not recorded, so guard 4's own delay shows */
        gctx_event(g, t_s, -1, (int)g->ps.reason, true, g->ps.detail);
        safety_guards_reset(&g->ps);
    }
}

static float tcd_ratio(const gctx_t *g, int z, int nb)
{
    /* ridethru_ratio_clamp(u_hold(z), u_hold(nb)) with u_hold = (sp - ambient) / K from the persisted model; 1.0 without a model on either side */
    if (!(g->ff_on[z] && g->ff_on[nb] && g->ff_k[z] > 0.0f && g->ff_k[nb] > 0.0f)) return 1.0f;
    const float r = g->ff_k[nb] / g->ff_k[z]; /* u_z / u_nb = (sp-amb)/K_z / ((sp-amb)/K_nb) */
    return r < 0.5f ? 0.5f : (r > 1.5f ? 1.5f : r);
}
static int tcd_neighbour(const gctx_t *g, int z, const bool *invalid_now)
{
    for (int d = 1; d < g->nz; d++) {
        if (z >= d && !s_tcd.rt[z - d] && !invalid_now[z - d]) return z - d;
        if (z + d < g->nz && !s_tcd.rt[z + d] && !invalid_now[z + d]) return z + d;
    }
    return -1;
}
/* guard 6 tripped zone `zone`: ride-through (true) or the run faults (false: gctx_event then counts it as a trip) */
static bool tcd_on_sensor_invalid(gctx_t *g, double t, int zone)
{
    const sfe_tick_info_t *ti = sfe_tick_info();
    if (zone < 0 || zone >= g->nz || s_tcd.rt[zone]) return true;
    if (g->nz > 1 && zone == 1 && !s_tcd.one_zone && !getenv("KILN_TUBE_J7RIDE")) return false; /* KILN_TUBE_J7RIDE=1 (j7ride, both firmwares updated: protocol >= 20 Pico, DRDY provider): the J7 zone may ride through. Default (unset): the J7 zone: ridethru_zone_uses_j7() -> GLOBAL FAULTED */
    bool inv[NZ];
    for (int k = 0; k < NZ; k++) inv[k] = ti->meas_invalid[k];
    if (tcd_neighbour(g, zone, inv) < 0) return false; /* no other working thermocouple: GLOBAL FAULTED */
    s_tcd.rt[zone] = true, s_tcd.rt_seen[zone] = true;
    s_tcd.rt_faults[zone]++;
    s_tcd.rt_recover_s[zone] = 0.0f;
    s_tcd.rt_last_duty[zone] = 0.0f;
    s_tcd.rt_entries++;
    if (s_tcd.first_rt_t < 0.0) s_tcd.first_rt_t = t;
    g->thermal_off[zone] = true; /* ridethru_guards_run(): the zone's own guards are off */
    return true;
}
/* tcdrop: the reading hold as built (tc_reading_hold.c, the REAL module: the same channel bank thermo_channels_read() applies), between the sensor and
 * everything the controller/guards/metrics see. KILN_TUBE_TCD_HOLD=0 switches it off, which reproduces the phase-1 (no hold) behaviour. */
static bool s_tcd_hold = true;
static bool s_tcd_no_model; /* tcdreal: the owner kiln has no stored model: fall threshold 100 C */
static cmp_ctx_t *s_tcd_cmp;
static float s_tcd_last_good[NZ];
static bool s_tcd_rt_fall[NZ];
static int s_tcd_held_events;
static void tcd_post(void *vctx, float *q, int nz, float dt_s)
{
    (void)vctx; (void)dt_s;
    gctx_t *g = s_tcd.g;
    if (!s_tcd.active || !g || !s_tcd_hold || !s_tcd_cmp) return;
    const uint32_t now_ms = (uint32_t)(s_tcd_cmp->tick * 1000);
    float raw[TC_HOLD_CH];
    bool ok[TC_HOLD_CH];
    for (int i = 0; i < TC_HOLD_CH; i++) { raw[i] = NAN; ok[i] = false; tc_hold_bank_set_threshold((uint8_t)i, 0.0f); }
    for (int i = 0; i < nz && i < NZ; i++) {
        raw[i] = q[i];
        ok[i] = isfinite(q[i]);
                if (!s_tcd.rt[i]) tc_hold_bank_set_threshold((uint8_t)i, tc_hold_threshold_c(isfinite(s_tcd_last_good[i]) ? s_tcd_last_good[i] : 0.0f, 20.0f, 13000.0f, g->ff_on[i] && !s_tcd_no_model));
    }
    tc_hold_bank_apply(raw, ok, NULL, (uint8_t)nz, now_ms);
    for (int i = 0; i < nz && i < NZ; i++) {
        q[i] = ok[i] ? raw[i] : NAN;
        if (ok[i]) s_tcd_last_good[i] = raw[i];
    }
    for (int i = 0; i < nz && i < NZ; i++) {
        if (!tc_hold_bank_dropped((uint8_t)i)) continue;
        tc_hold_bank_clear_dropped((uint8_t)i);
        if (s_tcd.rt[i]) continue;
        if (tcd_on_sensor_invalid(g, (double)s_tcd_cmp->tick, i)) { /* false for the J7 zone and a zone with no working neighbour: accepted as real */
            s_tcd_rt_fall[i] = true;
            if (g->n_ev < TRIP_EV_MAX) { trip_ev_t *e = &g->ev[g->n_ev++]; e->t = (double)s_tcd_cmp->tick, e->zone = i, e->reason = -1, e->pico = false; snprintf(e->detail, sizeof(e->detail), "ride-through entered (reading dropped)"); }
        }
    }
}
/* return rule of a fall-entered zone: within TC_HOLD_RECOVER_BAND_C of the median of the working neighbours */
static bool tcd_near_neighbours(const gctx_t *g, int z)
{
    const sfe_tick_info_t *ti = sfe_tick_info();
    float v[NZ];
    int n = 0;
    for (int k = 0; k < g->nz; k++) if (k != z && !s_tcd.rt[k] && isfinite(ti->meas_c[k])) v[n++] = ti->meas_c[k];
    if (n == 0 || !isfinite(ti->meas_c[z])) return false;
    for (int a = 1; a < n; a++) { float t = v[a]; int b = a - 1; while (b >= 0 && v[b] > t) { v[b + 1] = v[b]; b--; } v[b + 1] = t; }
    const float med = (n & 1) ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
    return fabsf(ti->meas_c[z] - med) <= TC_HOLD_RECOVER_BAND_C;
}
static void tcd_gate(void *vctx, int z, bool invalid, const float duty_out[SFE_MAX_ZONES], sfe_gate_t *gt)
{
    (void)vctx;
    gctx_t *g = s_tcd.g;
    if (!s_tcd.active || !g) return;
    if (s_tcd.rt[z]) {
        if (!invalid && (!s_tcd_rt_fall[z] || tcd_near_neighbours(g, z))) s_tcd.rt_recover_s[z] += 1.0f; else s_tcd.rt_recover_s[z] = 0.0f;
        if (s_tcd.rt_recover_s[z] >= 30.0f && s_tcd.rt_faults[z] <= 3) { /* RT_RECOVER_DEBOUNCE_S, RT_MAX_FAULTS: not latched */
            gt->reseed = true, gt->reseed_duty = s_tcd.rt_last_duty[z];
            s_tcd.rt[z] = false, s_tcd.rt_exits++, s_tcd.was_inv[z] = false, s_tcd_rt_fall[z] = false;
            g->thermal_off[z] = false;
            thermal_guard_reset(&g->gs[z]);
            return;
        }
        const sfe_tick_info_t *ti = sfe_tick_info();
        bool inv[NZ];
        for (int k = 0; k < NZ; k++) inv[k] = ti->meas_invalid[k];
        const int nb = tcd_neighbour(g, z, inv);
        float d = 0.0f;
        if (nb >= 0 && g->ff_on[z] && g->ff_on[nb]) d = duty_out[nb] * tcd_ratio(g, z, nb); /* no model on either side: duty 0, never a 1:1 copy */
        d = d > 1.0f ? 1.0f : (d < 0.0f ? 0.0f : d);
        gt->override = true, gt->duty = d, gt->rt = true;
        s_tcd.rt_last_duty[z] = d;
        return;
    }
    if (invalid) { s_tcd.was_inv[z] = true; gt->override = true, gt->duty = 0.0f, gt->hold_lock = true; return; }
    if (s_tcd.was_inv[z]) { gt->rederive = true; s_tcd.was_inv[z] = false; }
}

/* ================================================================================================================
 * Equivalent cone (the E3q witness scale: heat-work estimator, offset 0 = a ramp at the finish rate reaching F = 1)
 * ================================================================================================================ */
#define CT_N 1300
static float s_ct_f[CT_N + 1][HEATWORK_KINETICS_COUNT];
static double s_ct_rate;
static void cone_ref(double rate)
{
    if (s_ct_rate == rate) return;
    heatwork_state_t h;
    heatwork_reset(&h);
    const float dt = (float)(360.0 / rate);
    int k = 0;
    for (double t = 400.0; k <= CT_N; t += rate / 3600.0 * (double)dt) {
        heatwork_accumulate(&h, (float)t, true, dt, true);
        while (k <= CT_N && t >= 400.0 + (double)k) { for (int c = 0; c < HEATWORK_KINETICS_COUNT; c++) s_ct_f[k][c] = (float)h.f[c]; k++; }
    }
    s_ct_rate = rate;
}
static double cone_temp_for_f(int c, double f)
{
    if (!(f > 0.0)) return -1.0;
    if (f > (double)s_ct_f[CT_N][c]) return 1.0e9;
    int lo = 0;
    while (lo < CT_N && (double)s_ct_f[lo + 1][c] < f) lo++;
    const double f0 = (double)s_ct_f[lo][c], f1 = (double)s_ct_f[lo + 1][c];
    return 400.0 + (double)lo + (f1 > f0 ? (f - f0) / (f1 - f0) : 0.0);
}
static double cone_offset(int c, double f, double rate)
{
    cone_ref(rate);
    const double te = cone_temp_for_f(c, f);
    if (te < 0.0) return -9.0;
    if (te > 1.0e8) return 9.0;
    const double t0 = cone_temp_for_f(c, 1.0);
    double o;
    if (te >= t0) { const int n = witness_neighbour_cone(c, +1); o = n < 0 ? 9.0 : (te - t0) / (cone_temp_for_f(n, 1.0) - t0); }
    else { const int n = witness_neighbour_cone(c, -1); o = n < 0 ? -9.0 : (te - t0) / (t0 - cone_temp_for_f(n, 1.0)); }
    return o < -9.0 ? -9.0 : (o > 9.0 ? 9.0 : o);
}

/* ================================================================================================================
 * Autotune (the real all-zones engine over the fake executor)
 * ================================================================================================================ */
static cmp_ctx_t s_bu_cmp;
static const sfe_result_t *s_bu_res; /* the bring-up session's result (static storage in the fake executor; filled at its close) */
static float s_bu_kp_first[NZ];      /* first k'-based Kp seen (1/(450 k') capped at the start Kp) */
static float s_bu_pico_tau;
static void tube_set_template(const sfe_cfg_t *t, float max_temp_c, float max_ramp)
{
    sfe_cfg_t c = *t;
    c.plant.sensor_noise_c = s_noise_c;
    c.reading_hook = cmp_hook;
    c.reading_hook_ctx = &s_bu_cmp;
    c.tc_cfg_tau_s = s_bu_cmp.mode == CMP_FIXED ? s_bu_cmp.tau_s : 0.0f; /* production path: tc_lag_comp_step on the controller reading */
    c.tc_ident_legacy = false;
    for (int z = 0; z < MAX31856_CHANNEL_COUNT; z++) (void)zones_config_set_tc_sheath_tau((uint8_t)z, c.tc_cfg_tau_s); /* the relay phase's lead */
    {
        cmp_mode_t m = s_bu_cmp.mode;
        float tau = s_bu_cmp.tau_s;
        double a = s_bu_cmp.sch_a, b = s_bu_cmp.sch_b;
        cmp_init(&s_bu_cmp, m, tau);
        s_bu_cmp.sch_a = a, s_bu_cmp.sch_b = b;
    }
    gctx_init(&s_bu_g, c.plant.zone_count, &s_bu_cmp, s_bu_pico_tau, NULL);
    (void)max_temp_c;
    c.trace = guard_trace;
    c.trace_ctx = &s_bu_g;
    fx_set_template(&c, max_temp_c, max_ramp);
}
#define sim_kiln_preset_by_name tube_preset_by_name
#define fx_set_template tube_set_template
#define main sim_autotune_m1_main
#include "sim_autotune_m1.c"
#undef main
#undef fx_set_template
#undef sim_kiln_preset_by_name
static float tube_rl_lead(void)
{
    float m = 0.0f;
    if (s_at.state == AUTOTUNE_ENGINE_ALLZONES && s_at.az_ws)
        for (int k = 0; k < NZ; k++) if (fabsf(s_at.az_ws->rl_lead_c[k]) > m) m = fabsf(s_at.az_ws->rl_lead_c[k]);
    return m;
}
static void tube_relay_tick(void)
{
    ph_note((double)g_test_stub_tick / 1000.0, AZ_P_RELAY);
    float v = tube_rl_lead();
    if (v > s_rl_lead_max) s_rl_lead_max = v;
}
static int tube_phase(void) { return (s_at.state == AUTOTUNE_ENGINE_ALLZONES && s_at.az_ws) ? (int)s_at.az_ws->ph : -1; }
/* AT-HEADROOM P4-PRE (test code only, KILN_TUBE_KP=1): the engine's own per-zone storage gains, C/s per unit duty. kp_use = the checkpoint fit (last window of ramp 1 against the hold duty);
 * kcold = the bootstrap warm-up value gb.kprime_cold; kgb = 1 / a3 of the grey-box fit the climb detector metric uses (a3 is duty per C/s); u_cp = checkpoint hold duty. */
static void tube_kp_dump(double t_s)
{
    if (!(s_at.state == AUTOTUNE_ENGINE_ALLZONES && s_at.az_ws)) return;
    const az_ws_t *w = s_at.az_ws;
    static sim_kiln_cfg_t s_kc;
    static bool s_kc_ok = false;
    if (t_s <= 300.5) {
        s_kc_ok = sim_kiln_preset_owner(&s_own, &s_kc);
        if (s_kc_ok) for (int z = 0; z < s_kc.zone_count; z++) s_kc.zone[z].plant.heater_power_w /= (float)m1_ct_of_t(M1_T_TEST_C); /* the plant the m1 run and m1_truth use (m1_setup): element power at the 1105 C current-rise factor */
        if (s_kc_ok) { /* the plant's true hold duty (a uniform reading, every zone): the Newton solve of sim_autotune_m1.c m1_hold_u; it does not converge above about 1000 C on this plant (NOCONV) */
            for (double tt = 600.0; tt <= 1300.0; tt += 100.0) { double uu[3]; const bool okk = m1_hold_u(&s_kc, tt, uu); printf("    HOLD true at %.0f C: %s %.3f %.3f %.3f\n", tt, okk ? "ok" : "NOCONV", uu[0], uu[1], uu[2]); }
        }
    }
    printf("    KP t=%.0f ph %d cp_done %d |", t_s, (int)w->ph, (int)w->cp_done);
    double tm = 0.0;
    for (int k = 0; k < NZ; k++) {
        const double a3 = w->gb[k].fit.ok ? w->gb[k].fit.a[2] : 0.0;
        tm += (double)w->last_good_c[k] / NZ;
        printf(" z%d rd %.1f kp_use %.4f kcold %.4f kgb %.4f u_cp %.3f |", k, (double)w->last_good_c[k], w->kp_use[k], w->gb[k].kprime_cold, a3 > 0.0 ? 1.0 / a3 : 0.0, w->u_cp[k]);
    }
    if (s_kc_ok && tm > 400.0 && tm < 1000.0) { /* the true hold duty at the mean reading (below the NOCONV range) */
        double u[3];
        if (m1_hold_u(&s_kc, tm, u)) printf(" TRUEHOLD at %.1f: %.3f %.3f %.3f", tm, u[0], u[1], u[2]);
    }
    printf("\n");
}

/* AT-BUDGETDEAD (test code only, KILN_TUBE_BDTL=t0,t1): the level (T_test), the budget flag, fire_pending, the in-phase count and per zone the detector's window inputs
 * (mean reading, mean commanded and delivered duty, 10 min slope in C/min, the fall and pinned counters). */
static void tube_bd_dump(double t_s)
{
    if (!(s_at.state == AUTOTUNE_ENGINE_ALLZONES && s_at.az_ws)) return;
    const az_ws_t *w = s_at.az_ws;
    printf("    BD t=%.0f ph %d t_test %.1f t_fire %.1f budget %d fire_pend %d inph %u cw_n %u |", t_s, (int)w->ph, (double)w->t_test_c, (double)w->t_fire_c,
           (w->flags & AUTOTUNE_AZ_FLAG_T_TEST_BUDGET) ? 1 : 0, w->fire_pending ? 1 : 0, (unsigned)w->gd_inph, (unsigned)w->cw_n);
    for (int k = 0; k < NZ; k++) {
        double st = 0.0, sd = 0.0, sc = 0.0, sx = 0.0;
        const double n = (double)AZ_WIN_N, xm = 0.5 * (n - 1.0);
        for (unsigned j = 0; j < AZ_WIN_N; j++) {
            const unsigned src = (w->cw_pos + j) % AZ_WIN_N;
            st += w->cw_t[k][src], sd += w->cw_d[k][src], sc += w->cw_c[k][src], sx += ((double)j - xm) * w->cw_t[k][src];
        }
        printf(" z%d tm %.1f uc %.3f ud %.3f slope %.3f fall %u pin %u |", k, st / n, sc / n, sd / n, sx / (n * (n * n - 1.0) / 12.0) / (double)AAZ_GB_SAMPLE_S * 60.0, (unsigned)w->gd_fall[k], (unsigned)w->gd_pin[k]);
    }
    printf("\n");
}

static void m1_finish(void)
{
    for (int k = 0; k < 200 && s_at.state == AUTOTUNE_ENGINE_ALLZONES; k++) {
        if (k == 0) autotune_engine_abort("tube study: stop");
        g_test_stub_tick += 1000u;
        (void)fx_tick();
        (void)autotune_az_task_tick();
    }
}

/* One configuration of the study */
typedef struct {
    const char *name;
    sim_owner_tc_t tc;
    cmp_mode_t cmp;
    float tau;            /* ESP and Pico tc_sheath_tau_s */
} study_cfg_t;
static const study_cfg_t k_cfgs[] = {
    {"bare, tau 0", SIM_OWNER_TC_BARE, CMP_OFF, 0.0f},
    {"tube, tau 0", SIM_OWNER_TC_TUBE, CMP_OFF, 0.0f},
    {"tube, tau 60", SIM_OWNER_TC_TUBE, CMP_FIXED, 60.0f},
    {"tube, tau(T)", SIM_OWNER_TC_TUBE, CMP_SCHED, 0.0f},
    {"fixed60 plant, tau 0", SIM_OWNER_TC_FIXED, CMP_OFF, 0.0f},
};
#define NCFG ((int)(sizeof(k_cfgs) / sizeof(k_cfgs[0])))

/* the tau(T) schedule: two points a firmware could measure (cold: from the bring-up first response; hot: at T_test) */
static double s_sch_t1 = 50.0, s_sch_tau1, s_sch_t2 = 1105.0, s_sch_tau2;
static void sched_points_from_truth(double err_cold, double err_hot)
{
    sim_kiln_cfg_t c;
    own_defaults(SIM_OWNER_TC_TUBE);
    if (!sim_kiln_preset_owner(&s_own, &c)) { fprintf(stderr, "sim_tube_study: sim_kiln_preset_owner refused the plant (for ownerkiln: a one-zone request, see docs/sim/OWNERKILN_MODEL.md ONEZ-PLANT)\n"); exit(2); }
    const sim_plant_cfg_t *p = &c.zone[1].plant;
    s_sch_tau1 = err_cold * (sim_tube_tau_wall_s(p, (float)s_sch_t1) + sim_tube_tau_wire_s(p, (float)s_sch_t1));
    s_sch_tau2 = err_hot * (sim_tube_tau_wall_s(p, (float)s_sch_t2) + sim_tube_tau_wire_s(p, (float)s_sch_t2));
}
static void cmp_setup(cmp_ctx_t *c, const study_cfg_t *sc)
{
    cmp_init(c, sc->cmp, sc->tau);
    if (sc->cmp == CMP_SCHED) cmp_sched_from_points(c, s_sch_t1, s_sch_tau1, s_sch_t2, s_sch_tau2);
}

typedef struct {
    bool ran;
    m1_out_t o;
    float l_meas[NZ], l_raw[NZ], k_est[NZ], kp_first[NZ];
    gctx_t g;          /* the bring-up guard trace (count mode) */
    float t25_reading[NZ];
    sim_kiln_cfg_t plant;
    az_result_t res[NZ]; bool res_ok[NZ]; /* the per-zone stored results (tcdrop H1: compared against the undisturbed run) */
} at_out_t;
static at_out_t s_at_out[NCFG];

static bool s_at_raw; /* KILN_TUBE_AT_RAW=1: the engine's snapshot carries the RAW reading (prototype: dwell/fit/h on raw, as the relay) */
static float snap_raw_hook(int z, float rd) { return (z >= 0 && z < NZ && isfinite(s_bu_cmp.raw[z])) ? s_bu_cmp.raw[z] : rd; }
static void run_autotune(int ci)
{
    g_fx_snap_reading_hook = s_at_raw ? snap_raw_hook : NULL;
    const study_cfg_t *sc = &k_cfgs[ci];
    at_out_t *a = &s_at_out[ci];
    memset(a, 0, sizeof(*a));
    own_defaults(sc->tc);
    if (s_stock_name) tube_preset_by_name(s_stock_name, &a->plant);
    else if (!sim_kiln_preset_owner(&s_own, &a->plant)) { fprintf(stderr, "sim_tube_study: sim_kiln_preset_owner refused the plant (for ownerkiln: a one-zone request, see docs/sim/OWNERKILN_MODEL.md ONEZ-PLANT)\n"); exit(2); }
    s_amb_c = s_own.ambient_c;
    cmp_setup(&s_bu_cmp, sc);
    s_bu_pico_tau = sc->tau;
    s_bu_res = NULL;
    s_m1_relay = getenv("KILN_TUBE_NORELAY") == NULL; /* kilnmodel round 5b (default off): the dwell-only set of this plant, the relay step skipped */
    { /* G1QUICK (default off): KILN_G1Q_GAINS=fit (the relay runs, its fit fails: QUICK) or skip (relay skipped: dwell-only SKIPPED result) stores the no-relay SIMC gains the plant would get from a dwell-only run */
        const char *gq = getenv("KILN_G1Q_GAINS");
        s_m1_fit_fail = gq && !strcmp(gq, "fit");
        if (gq && !strcmp(gq, "skip")) s_m1_relay = false;
    }
    s_phase_fn = tube_phase;
    s_kp_fn = getenv("KILN_TUBE_KP") ? tube_kp_dump : NULL;
    s_bd_fn = NULL;
    if (getenv("KILN_TUBE_BDTL") && sscanf(getenv("KILN_TUBE_BDTL"), "%lf,%lf", &s_bd_t0, &s_bd_t1) == 2) s_bd_fn = tube_bd_dump;
    g_m1_relay_tick_hook = tube_relay_tick; /* the relay phase runs on the harness plant: the trace is not called there */
    s_rl_lead_max = 0.0f;
    s_phl_n = 0, s_phl_last = -99;
    const char *mt = getenv("KILN_TUBE_AT_TICKS");
    m1_run(s_stock_name ? s_stock_name : "owner", NULL, s_at_ticks_force > 0 ? s_at_ticks_force : (mt ? atoi(mt) : (int)AUTOTUNE_AZ_RUN_CAP_S + 600), &a->o);
    for (int zq = 0; zq < NZ; zq++) a->res_ok[zq] = autotune_engine_get_az_result((uint8_t)zq, &a->res[zq]);
    m1_finish();
    a->ran = true;
    a->g = s_bu_g;
    /* the engine stub's sheath tau (set from the template) reaches the relay phase: with a tube configured it saw a lead */
    if (sc->cmp == CMP_FIXED && sc->tau > 0.0f && getenv("KILN_TUBE_CTOT") == NULL && s_owner_variant < 0) { /* stock plant only: at the real (3x slower) rate the 16 h budget ends before the relay */
        TEST_CHECK((a->o.flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u, "tube tau 60: the all-zones relay phase finished (RELAY_DONE)");
        TEST_CHECK(s_rl_lead_max > 0.5f, "tube tau 60: the relay phase saw a non-zero sheath lead");
    }
    const sfe_result_t *r = s_bu_res;
    for (int z = 0; z < NZ; z++) {
        a->l_meas[z] = s_bu_g.l_meas[z], a->l_raw[z] = s_bu_g.l_raw[z];
        a->k_est[z] = r ? r->adapt_k_est[z] : NAN;
        const float kpd = boot_pi_start_kp(KILN_MAX_C);
        a->kp_first[z] = (a->k_est[z] > 0.0f) ? fminf(kpd, 1.0f / (450.0f * a->k_est[z])) : kpd;
    }
}

/* gains a firing gets from an autotune result (what Accept stores; the E3q M1 arm) */
static zone_cfg_t s_fz[NZ];
static bool zones_from_at(const at_out_t *a, sfe_zone_t z[SFE_MAX_ZONES], bool *fz_on)
{
    sfe_cfg_t d;
    sfe_cfg_default(&d);
    *fz_on = false;
    memset(s_fz, 0, sizeof(s_fz));
    bool ok = a->o.state == AUTOTUNE_ENGINE_DONE;
    for (int i = 0; i < s_nzs; i++) {
        const az_result_t *r = &a->o.res[i];
        z[i] = d.zone[i];
        if (!(isfinite(r->kp) && r->kp > 0.0f && isfinite(r->ti_s) && r->ti_s > 0.0f)) { ok = false; continue; }
        float l_store = (isfinite(r->ff_l_s) && r->ff_l_s > 0.0f) ? r->ff_l_s : r->l_s;
        z[i].pid = (pid_cfg_t){.kp = r->kp, .ki = r->kp / r->ti_s, .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f, .pid_range_c = 25.0f};
        z[i].derive_range = true;
        zone_cfg_t *f = &s_fz[i];
        if (isfinite(r->k) && isfinite(r->tau_s) && isfinite(l_store) && r->k > 0.0f && r->tau_s > 0.0f && l_store > 0.0f) {
            z[i].ff_enabled = true, z[i].ff_k_dc = r->k, z[i].ff_tau_s = r->tau_s, z[i].ff_dead_time_s = l_store;
            f->model_k_dc = r->k, f->model_tau_s = r->tau_s, f->model_dead_time_s = l_store;
            f->model_fit_temp_c = a->o.t_test_c, f->model_fit_ambient_c = s_own.ambient_c, f->max_temp_c = KILN_MAX_C;
            if ((r->flags & AUTOTUNE_AZ_RF_TWO_POINT) && isfinite(r->alpha) && isfinite(r->beta) &&
                zone_loss_params_valid(ZONE_LOSS_SOURCE_DWELL, r->alpha, r->beta, s_own.ambient_c, s_at.az_t_cp_c, a->o.t_test_c)) {
                f->loss_source = ZONE_LOSS_SOURCE_DWELL, f->loss_alpha = r->alpha, f->loss_beta = r->beta;
                f->loss_t_amb_c = s_own.ambient_c, f->loss_t_lo_c = s_at.az_t_cp_c, f->loss_t_hi_c = a->o.t_test_c;
                *fz_on = true;
            }
        }
    }
    return ok;
}

/* gains for the firing parts: the configuration's own accepted result, else (its autotune failed) the tube tau 0 run's gains, so
 * the configurations still differ only in the plant and the lag compensation */
static bool gains_for(int ci, sfe_zone_t z[SFE_MAX_ZONES], bool *fz_on)
{
    { const char *gf = getenv("KILN_G1Q_GAINSFROM"); if (gf && gf[0] >= '0' && gf[0] <= '9' && s_at_out[gf[0] - '0'].ran && zones_from_at(&s_at_out[gf[0] - '0'], z, fz_on)) return true; } /* G1QUICK (default off): this plant's firings take the gains of another configuration's autotune (the nominal-gains arm) */
    if (zones_from_at(&s_at_out[ci], z, fz_on)) return true;
    return ci != 1 && s_at_out[1].ran && zones_from_at(&s_at_out[1], z, fz_on);
}

/* ================================================================================================================
 * Closed-loop firing with faults (sfe stepwise), guards, truth and cone tracking
 * ================================================================================================================ */
typedef enum { F_NONE = 0, F_WELD, F_WELD_ALL, F_DEAD, F_K4_OPEN, F_TC_OUT, F_TC_SHORT, F_TCD, F_LID, F_TC_FROZEN, F_TC_FROZEN_NOISY, F_HALF, F_TC_STICK10 } fault_t;
static const char *fault_name(fault_t f)
{
    static const char *n[] = {"none", "welded SSR", "all SSRs stuck on", "dead element", "K4 open (all heat lost)", "TC pulled out", "TC shorted at head", "reading disturbance (tcdrop)", "lid open (extra loss on every zone)", "TC frozen (exact)", "TC frozen (+0.3 C noise)", "half-power zone (one of two elements open)"};
    return n[f];
}
typedef struct {
    fault_t f;
    int zone;
    float at_c;      /* inject when the faulted zone's TRUE field (S node) first reaches this; <= ambient = at the start */
    bool at_peak;    /* inject when the schedule's peak hold begins */
    bool at_cool;    /* inject when the schedule's programmed cool segment begins */
    float frac;      /* F_WELD: > 0 and < 1 = the welded element delivers only this fraction of its power (a partial weld) */
    /* F_TCD: the disturbance. zone = the zone whose true field triggers the injection; tcd_zmask = the zones disturbed; at_peak waits at_peak_delay_s into the peak dwell */
    int tcd_kind;
    float tcd_step_c;
    long tcd_dur_s;  /* 0 = permanent */
    uint8_t tcd_zmask;
    float at_peak_delay_s;
    long tcd_period_s; /* tcdflap: > 0 repeats the dropout of tcd_dur_s every tcd_period_s for the rest of the run (a flapping connector) */
} fault_spec_t;
typedef struct {
    bool ran, injected, tripped, reached_peak;
    double inj_t, trip_t;
    int trip_reason, trip_zone;
    bool trip_pico;
    char trip_path[10]; /* guard 3: "rate", "margin" or "current" */
    float s_at_trip, e_at_trip, rd_at_trip;      /* faulted zone: true field, element, reading at the trip */
    float s_max, e_max, s_max_post, e_max_post;  /* faulted zone, max before / after the trip (after: all heat cut) */
    float s_max_any, rd_max_any;                 /* any zone, whole run */
    float s_max_inj_any;                         /* F_TCD: any zone, true field, from the injection to the end of the run (with the post-trip free cool) */
    int rt_entries, rt_exits;                    /* F_TCD: ride-through entries / exits */
    int held_ev, held_longest_s;                 /* F_TCD: reading-hold episodes (tc_reading_hold) and the longest, seconds */
    double first_rt_t;                           /* F_TCD: time of the first ride-through entry, < 0 none */
    long inj_tick;                               /* the tick of the injection */
    float fall_max[4];                           /* worst zone: largest fall of the MEASURED reading over 1 / 5 / 30 / 120 s windows that lie wholly after the injection (C) */
    bool cone_cut;                               /* F_TCD: the run was cut by a trip; cone_end is the offset at the end of the post-trip free cool, not at the end of the hold */
    float s_peak_z[NZ], spread_max_c;            /* owner_real rehearsal: per-zone peak of the true field, largest max-min of S across the zones once any zone is over 100 C */
    double t_cone0[NZ], t_fix;                   /* weaktop: first time the true field (S) heat work reaches the cone (-1 never); time the finish prototype ended the schedule (-1 none) */
    float g5_max;                                /* any zone, whole run: raw + max(0, lead), what guard 5 and S1 compare */
    int false_trips;                             /* trips before injection */
    double ct_weld_delay, ct_dead_delay;         /* prototype CT evidence: seconds after injection, < 0 none */
    double ct12_delay[G12_NVAR];                 /* g12study shadow detector: seconds after injection of its first fire (any zone), < 0 none */
    int ct12_false[G12_NVAR];                    /* ... and fires before the injection (or in a run with none): false positives */
    gctx_t g;
    /* cone */
    /* nodes: 0 S (true field), 1 measured reading, 2 @C (cone node), 3 @L (load node), 4 controller reading. Offset (cones) at the END OF THE
     * HOLD (the schedule ends or its cool segment starts), and the extra cones accumulated in the 60 min after (heat off unless a cool is programmed) */
    double cone_end[5][NZ], cone_tail[5][NZ];
    double fx_end[5][NZ]; /* F at the study's firing cone (s_wt_xc) at the end */
    double fx_tail[5][NZ]; /* the same, through the tail: until every zone's sensor node is below peak - 150 C (programmed cool or natural coast) */
    double t_floor; /* time every zone was below peak - 150 C (-1: not reached) */
    double coast_fc[NZ]; /* weaktop: the end rule's forecast coast per zone (local cone, NaN none) */
    bool cone_ok;
    double t_sp_final, t_run_end;             /* first tick the setpoint is at the last segment's target; last tick of the run */
    double t_end, t_at_peak_sp, hold_actual;  /* end of the hold, first tick the setpoint is at the peak, their difference (s) */
    float s_mean60_over, s_ripple_p2p;        /* max over zones of (60 s mean of S - peak target) before the end; ripple peak to peak (S minus its 60 s mean) */
    /* low-temperature holds: per hold, worst over zones: reading overshoot, true overshoot, second-half p2p */
    float hold_over[4], hold_over_true[4], hold_p2p[4];
    int n_holds;
    /* lead error samples: at temperatures, (S - raw), (S - controller reading) on the middle zone while ramping */
    float lead_t[8], lead_raw_err[8], lead_cmp_err[8];
    sfe_result_t r;
} fire_out_t;

#define LEAD_N 6
static const float k_lead_t[LEAD_N] = {100, 300, 600, 900, 1100, 1250};

static float hm_mean(const float *r)
{
    double m = 0.0;
    for (int j = 0; j < 60; j++) m += r[j];
    return (float)(m / 60.0);
}
static const char *s_preset_name = NULL; /* KILN_TUBE_PART=weak only: a named kiln preset instead of the owner kiln */
static int s_weak_zone = -1;              /* ... and its element weakened to s_weak_frac of the power */
static float s_weak_frac = 1.0f;
static int s_dwell1s_seg = -1;  /* the hold-0 segment that gets a 1 s dwell phase (the gate and hold clock only run in a dwell) */
static float s_fr_start_c, s_fr_p0, s_fr_p1; /* part fr: warm start and pause window for the next firing() */
/* ---- weaktop study (docs/sim/WEAKTOP_STUDY.md): timeline, executor weak-zone release, heat-work finish prototypes ---- */
#define TL_MAX 1400
typedef struct {
    double t;
    float sp[NZ], rd[NZ], s[NZ], duty[NZ], cone_s[NZ], cone_m[NZ];
    int seg;
    bool dwelling, lock, arr, stretched;
    uint8_t fs_mask;
    sfe_probe_t pr;
    float e_est, s_est, f_guard, f_weak;
} tl_row_t;
static bool s_tl_on;
static tl_row_t s_tl[TL_MAX];
static int s_tl_n;
static int s_wt_xc = -1;          /* study: the cone whose F is kept at the end of a run (fx_end), -1 = the label cone */
static bool s_wt_wzr;           /* run the executor's weak-zone release (WP-WZ) in the sfe loop */
static int s_wt_trim_zone = -1;   /* study rows: a witness trim of s_wt_trim_c on this zone from the start */
static float s_wt_trim_c;
static int s_wt_stretch_pct;    /* ramp_assist_stretch_max_pct (0 = the sfe default 100) */
static int s_wt_fin_mode;        /* sim_firing_eval wzr_finish_mode: 0 = the production heating-end rule, 1 = ignored, 2 = the phase 1 zero-excess variant (E >= 0) */
static int s_witness_seg = -1;  /* the segment the next firing() names as the witness (cone) peak segment (production hold-clock rule), -1 = none */
static void firing(const study_cfg_t *sc, const sfe_zone_t z[SFE_MAX_ZONES], bool fz_on, const sfe_seg_t *seg, int nseg, const fault_spec_t *fs,
                   double post_s, int cone_idx, double finish_rate, fire_out_t *o)
{
    static cmp_ctx_t cmp;
    static gctx_t g;
    memset(o, 0, sizeof(*o));
    int nzr = NZ; /* zones of this run: 3, or 1 for the tcdrop one-zone kiln (s_tcd_one_zone) */
    own_defaults(sc->tc);
    sfe_cfg_t cfg;
    sfe_cfg_default(&cfg);
    if (s_preset_name) sim_kiln_preset_by_name(s_preset_name, &cfg.plant);
    else {
        sim_kiln_preset_owner(&s_own, &cfg.plant);
        for (int i = 0; i < nzr; i++) {
            cfg.plant.zone[i].plant.heater_power_w *= (getenv("KILN_TUBE_FIREPWR") ? (float)atof(getenv("KILN_TUBE_FIREPWR")) : 1.0f); /* G3MARGIN row C: the real kiln's cold full-power rate */
            cfg.plant.zone[i].plant.heater_power_w /= (float)m1_ct_of_t(1105.0);
        }
    }
    cfg.plant.sensor_noise_c = s_noise_c;
    if (s_tcd_one_zone) cfg.plant.zone_count = 1; /* tcdrop: the one-zone kiln (the owner preset's zone 0 alone) */
    nzr = cfg.plant.zone_count;
    cfg.ramp_assist = true, cfg.dwell_lock = true, cfg.stagger_windows = true;
    cfg.dwell1s_on = s_dwell1s_seg >= 0, cfg.dwell1s_seg = (uint8_t)(s_dwell1s_seg >= 0 ? s_dwell1s_seg : 0);
    cfg.witness_seg_on = s_witness_seg >= 0, cfg.witness_seg = (uint8_t)(s_witness_seg >= 0 ? s_witness_seg : 0);
    cfg.weak_release_on = s_wt_wzr;
    if (s_wt_trim_zone >= 0 && s_wt_trim_zone < SFE_MAX_ZONES) cfg.zone_trim_c[s_wt_trim_zone] = s_wt_trim_c;
    cfg.wzr_finish_mode = (uint8_t)s_wt_fin_mode;
    if (s_wt_stretch_pct > 0) cfg.stretch_max_pct = (uint16_t)s_wt_stretch_pct;
    for (int i = 0; i < nzr; i++) cfg.zone[i] = z[i];
    cfg.n_seg = nseg;
    cfg.start_c = s_fr_start_c, cfg.pause_t0_s = s_fr_p0, cfg.pause_t1_s = s_fr_p1; /* firstresp rows */
    for (int k = 0; k < nseg; k++) cfg.seg[k] = seg[k];
    cmp_setup(&cmp, sc);
    cfg.reading_hook = cmp_hook, cfg.reading_hook_ctx = &cmp;
    cfg.tc_cfg_tau_s = sc->cmp == CMP_FIXED ? sc->tau : 0.0f, cfg.tc_ident_legacy = false; /* production path */
    s_tube_declared = sc->tc == SIM_OWNER_TC_TUBE && !getenv("KILN_FTC_NOTUBEFLOOR");
    gctx_init(&g, nzr, &cmp, sc->tau, z);
    cfg.trace = guard_trace, cfg.trace_ctx = &g, cfg.trace_after_pid = true; /* g4below: the guard sees the duty computed from the same reading, as the firmware does */
    memset(&s_tcd, 0, sizeof(s_tcd));
    s_tcd.first_rt_t = -1.0;
    ftc_reset();
    s_ftc_run = true;
    if (s_ftc_p) cfg.zone_gate = ftc_gate, cfg.zone_gate_ctx = &g;
    if (fs && (fs->f == F_TCD || fs->f == F_LID)) {
        s_tcd.active = true, s_tcd.one_zone = s_tcd_one_zone, s_tcd.g = &g;
        cfg.zone_gate = tcd_gate;
        cfg.readings_post = tcd_post;
        tc_hold_bank_reset();
        memset(s_tcd_rt_fall, 0, sizeof(s_tcd_rt_fall));
        for (int ii = 0; ii < NZ; ii++) s_tcd_last_good[ii] = NAN;
        s_tcd_cmp = &cmp;
    }
    sfe_fake_zone_cfg_clear();
    if (fz_on) for (int i = 0; i < nzr; i++) sfe_fake_zone_cfg_set(i, &s_fz[i]);
    sfe_session_t *S = sfe_open(&cfg, &o->r);
    if (!S) { printf("  firing: sfe_open failed\n"); return; }
    o->ran = true;
    if (s_weak_zone >= 0) sim_kiln_inject_element_weak(sfe_plant_state(S), sfe_plant_cfg(S), s_weak_zone, s_weak_frac);
    g.arm_t = 1e18; /* no fault yet: every trip is a false trip */
    g.st = sfe_plant_state(S);
    heatwork_state_t hw[5][NZ];
    for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) heatwork_reset(&hw[n][i]);
    double cnode[NZ];
    for (int i = 0; i < nzr; i++) cnode[i] = cfg.plant.zone[i].plant.ambient_c;
    bool ended = false;
    double tail_end_t = 1e18;
    bool tail2 = false; /* the through-the-tail snapshot (fx_tail) is taken: accumulation stops */
    const double WT_TAIL_CAP_S = 40.0 * 3600.0;
    o->t_floor = -1.0;
    float rip_min[NZ], rip_max[NZ];
    for (int i = 0; i < nzr; i++) rip_min[i] = 1e9f, rip_max[i] = -1e9f;
    o->t_at_peak_sp = -1.0;
    o->t_fix = -1.0;
    for (int i = 0; i < NZ; i++) o->t_cone0[i] = -1.0;
    s_tl_n = 0;
    double tl_dsum[NZ] = {0};
    int tl_dn = 0;
    int pk_seg = 0;
    for (int k = 0; k < nseg; k++) if (seg[k].target_c > seg[pk_seg].target_c) pk_seg = k;
    o->t_sp_final = -1.0;
    o->s_mean60_over = -1e9f;
    bool tail_done = false;
    double peak_target = 0.0;
    for (int k = 0; k < nseg; k++) if (seg[k].target_c > peak_target) peak_target = seg[k].target_c;
    bool cut = false;
    double cut_t = 0.0, t = 0.0, peak_dwell_s = 0.0;
    int lead_k = 0;
    /* hold tracking */
    int cur_hold = -1;
    double hold_t0 = 0.0, hold_len = 0.0;
    float hold_min[NZ], hold_max[NZ];
    float prev_sp = -1e9f;
    static float lr_s[60], lr_w[60], lr_c[60], hm_s[NZ][60], hm_raw[NZ][60], hm_rd[NZ][60];
    for (int i = 0; i < nzr; i++) for (int j = 0; j < 60; j++) hm_s[i][j] = hm_raw[i][j] = hm_rd[i][j] = cfg.plant.zone[i].plant.ambient_c;
    long tick = 0;
    static float fr_ring[NZ][128];
    memset(fr_ring, 0, sizeof(fr_ring));
    for (;;) {
        bool more = sfe_step(S);
        tick++;
        t = g.t_now;
        sim_kiln_state_t *st = sfe_plant_state(S);
        sim_kiln_cfg_t *pc = sfe_plant_cfg(S);
        const sfe_tick_info_t *ti = sfe_tick_info();
        float sp = g.sp[0];
        o->t_run_end = t;
        if (o->t_sp_final < 0.0 && nseg >= 2 && sfe_cur_seg(S) == nseg - 1 && sp <= seg[nseg - 1].target_c + 0.01f) o->t_sp_final = t;
        /* truth */
        float smax = -1e9f;
        {
            float lo = 1e9f, hi = -1e9f;
            for (int i = 0; i < nzr; i++) { const float sv = st->zone[i].sensor_node_c; if (sv < lo) lo = sv; if (sv > hi) hi = sv; if (sv > o->s_peak_z[i]) o->s_peak_z[i] = sv; }
            if (hi > 100.0f && hi - lo > o->spread_max_c) o->spread_max_c = hi - lo;
        }
        for (int i = 0; i < nzr; i++) {
            float s = st->zone[i].sensor_node_c, rdv = g.rd[i];
            if (s > o->s_max_any) o->s_max_any = s;
            if (rdv > o->rd_max_any) o->rd_max_any = rdv;
            if (isfinite(cmp.raw[i]) && cmp.raw[i] + fmaxf(0.0f, cmp.lead[i]) > o->g5_max) o->g5_max = cmp.raw[i] + fmaxf(0.0f, cmp.lead[i]);
            if (s > smax) smax = s;
            if (cone_idx >= 0 && !tail2) {
                /* the study's cone node C: a 120 s lag of the mean of element and load, as sim_witness builds it (CONE_TAU_S); L = the load node */
                cnode[i] += (0.5 * (double)sim_kiln_element_c(st, i) + 0.5 * (double)st->zone[i].load_c - cnode[i]) / 120.0;
                heatwork_accumulate(&hw[0][i], s, true, 1.0f, true);
                heatwork_accumulate(&hw[1][i], cmp.raw[i], isfinite(cmp.raw[i]), 1.0f, true);
                heatwork_accumulate(&hw[2][i], (float)cnode[i], true, 1.0f, true);
                heatwork_accumulate(&hw[3][i], st->zone[i].load_c, true, 1.0f, true);
                heatwork_accumulate(&hw[4][i], rdv, isfinite(rdv), 1.0f, true);
            }
        }
        /* weaktop study: timeline rows (every 300 s), the first time each zone's true heat work reaches the cone, and the finish prototype */
        if (cone_idx >= 0 && !ended) {
            if ((tick % 10) == 0) for (int i = 0; i < NZ; i++) if (o->t_cone0[i] < 0.0 && cone_offset(cone_idx, hw[0][i].f[cone_idx], finish_rate) >= 0.0) o->t_cone0[i] = t;
        }
        if (s_tl_on) {
            for (int i = 0; i < NZ; i++) tl_dsum[i] += g.dty[i];
            tl_dn++;
            if (!ended && (tick % 300) == 0 && s_tl_n < TL_MAX) {
                tl_row_t *r = &s_tl[s_tl_n++];
                memset(r, 0, sizeof(*r));
                r->t = t;
                sfe_probe(&r->pr);
                sfe_probe_wzr_es(&r->e_est, &r->s_est, &r->f_guard, &r->f_weak);
                r->seg = sfe_cur_seg(S), r->dwelling = ti->dwelling, r->lock = ti->ramp_lock_held, r->arr = ti->arrival_waiting, r->stretched = ti->stretched;
                for (int i = 0; i < NZ; i++) {
                    r->sp[i] = g.sp[i], r->rd[i] = g.rd[i], r->s[i] = st->zone[i].sensor_node_c, r->duty[i] = (float)(tl_dsum[i] / tl_dn);
                    if (cone_idx >= 0) r->cone_s[i] = (float)cone_offset(cone_idx, hw[0][i].f[cone_idx], finish_rate), r->cone_m[i] = (float)cone_offset(cone_idx, hw[1][i].f[cone_idx], finish_rate);
                    if (ti->finish_short[i]) r->fs_mask |= (uint8_t)(1u << i);
                    tl_dsum[i] = 0.0;
                }
                tl_dn = 0;
            }
        }
        /* lead error on the middle zone while ramping up: one-window (60 s) means, so the SSR-window ripple of the field cancels */
        {
            const int j = (int)(tick % 60);
            lr_s[j] = st->zone[1].sensor_node_c, lr_w[j] = cmp.raw[1], lr_c[j] = g.rd[1];
            if (tick >= 60 && lead_k < LEAD_N && ti->valid && !ti->dwelling) {
                double ms = 0, mw = 0, mc = 0;
                for (int q = 0; q < 60; q++) ms += lr_s[q], mw += lr_w[q], mc += lr_c[q];
                ms /= 60.0, mw /= 60.0, mc /= 60.0;
                if (ms >= k_lead_t[lead_k]) {
                    o->lead_t[lead_k] = k_lead_t[lead_k];
                    o->lead_raw_err[lead_k] = (float)(ms - mw);
                    o->lead_cmp_err[lead_k] = (float)(ms - mc);
                    lead_k++;
                }
            }
        }
        for (int i = 0; i < nzr; i++) {
            const int j = (int)(tick % 60);
            hm_s[i][j] = st->zone[i].sensor_node_c, hm_raw[i][j] = cmp.raw[i], hm_rd[i][j] = g.rd[i];
        }
        /* holds (setpoint flat at a segment target) */
        if (ti->valid && ti->dwelling && fabsf(sp - prev_sp) < 1e-4f) {
            int hk = -1;
            for (int k = 0; k < nseg; k++) if (fabsf(seg[k].target_c - sp) < 0.01f && seg[k].hold_s > 0.0f) { hk = k; hold_len = seg[k].hold_s; break; }
            if (hk >= 0 && hk != cur_hold && o->n_holds < 4) {
                cur_hold = hk, hold_t0 = t;
                o->n_holds++;
                for (int i = 0; i < nzr; i++) hold_min[i] = 1e9f, hold_max[i] = -1e9f;
                o->hold_over[o->n_holds - 1] = -1e9f, o->hold_over_true[o->n_holds - 1] = -1e9f;
            }
            if (hk >= 0 && hk == cur_hold) {
                int h = o->n_holds - 1;
                for (int i = 0; i < nzr; i++) { /* 60 s (one SSR window) means: the window ripple of the field is not an overshoot */
                    const float m_rd = hm_mean(hm_rd[i]), m_raw = hm_mean(hm_raw[i]), m_s = hm_mean(hm_s[i]);
                    float e = m_rd - sp, et = m_s - sp;
                    if (m_raw - sp > e) e = m_raw - sp;
                    if (e > o->hold_over[h]) o->hold_over[h] = e;
                    if (et > o->hold_over_true[h]) o->hold_over_true[h] = et;
                    if (t - hold_t0 >= 0.5 * hold_len) {
                        if (m_raw < hold_min[i]) hold_min[i] = m_raw;
                        if (m_raw > hold_max[i]) hold_max[i] = m_raw;
                        if (hold_max[i] - hold_min[i] > o->hold_p2p[h]) o->hold_p2p[h] = hold_max[i] - hold_min[i];
                    }
                }
            }
        }
        prev_sp = sp;
        if (ti->valid && ti->dwelling && fabsf(sp - (float)peak_target) < 0.5f) o->reached_peak = true;
        if (o->t_at_peak_sp < 0.0 && sp >= (float)peak_target - 0.01f) o->t_at_peak_sp = t;
        if (!ended && tick >= 60) {
            for (int i = 0; i < nzr; i++) {
                const float m = hm_mean(hm_s[i]);
                if (m - (float)peak_target > o->s_mean60_over) o->s_mean60_over = m - (float)peak_target;
                if (sp >= (float)peak_target - 10.0f) { /* the last 10 setpoint-degrees (10 min at 60 C/h): the ripple window, mean removed */
                    const float r = st->zone[i].sensor_node_c - m;
                    if (r < rip_min[i]) rip_min[i] = r;
                    if (r > rip_max[i]) rip_max[i] = r;
                }
            }
        }
        /* end of the hold: the controller starts the programmed cool (its segment becomes current) */
        if (cone_idx >= 0 && !ended && nseg >= 2 && sfe_cur_seg(S) == nseg - 1 && seg[nseg - 1].target_c < seg[nseg - 2].target_c) {
            ended = true, o->t_end = t, tail_end_t = t + 3600.0;
            for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) o->cone_end[n][i] = cone_offset(cone_idx, hw[n][i].f[cone_idx], finish_rate); for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) o->fx_end[n][i] = hw[n][i].f[s_wt_xc >= 0 ? s_wt_xc : cone_idx];
            { sfe_probe_t pf; sfe_probe(&pf); if (pf.wzr_fin && o->t_fix < 0.0) { o->t_fix = (double)pf.wzr_fin_t_s; for (int zi = 0; zi < NZ; zi++) o->coast_fc[zi] = (double)pf.wzr_coast_fc[zi]; } } /* ENDRULE2: a heating end the run continued past */
        }
        if (ended && t >= tail_end_t - 0.5 && !tail_done) {
            tail_done = true, o->cone_ok = true;
            for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) o->cone_tail[n][i] = cone_offset(cone_idx, hw[n][i].f[cone_idx], finish_rate) - o->cone_end[n][i];
        }
        if (tail_done && !tail2) { /* through the tail: the run goes on (programmed cool) until every zone is below peak - 150 C */
            bool below = true;
            for (int i = 0; i < nzr; i++) if (st->zone[i].sensor_node_c >= (float)(peak_target - 150.0)) below = false;
            if (below || t - o->t_end > WT_TAIL_CAP_S) {
                tail2 = true, o->t_floor = below ? t : -1.0;
                for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) o->fx_tail[n][i] = hw[n][i].f[s_wt_xc >= 0 ? s_wt_xc : cone_idx];
                break;
            }
        }
        /* fault injection */
        if (fs && fs->f != F_NONE && !o->injected) {
            const int fz = fs->zone;
            const bool at_peak_now = ti->valid && ti->dwelling && fabsf(sp - (float)peak_target) < 0.5f;
            if (at_peak_now) peak_dwell_s += 1.0; else peak_dwell_s = 0.0;
            static double reach_t = -1.0; if (!o->injected && reach_t < 0.0 && st->zone[fz].sensor_node_c >= fs->at_c) reach_t = t; if (t < 1.0) reach_t = -1.0;
            bool go = fs->at_cool ? (g.cool_t0 < 1e17) : fs->at_peak ? (at_peak_now && peak_dwell_s >= (double)fs->at_peak_delay_s)
                                  : (fs->at_c <= pc->zone[fz].plant.ambient_c + 1.0f || st->zone[fz].sensor_node_c >= fs->at_c);
            if (go && getenv("KILN_G1Q_PHASE") && !fs->at_peak && !fs->at_cool && reach_t >= 0.0 && t < reach_t + atof(getenv("KILN_G1Q_PHASE"))) go = false; /* G1QUICK (default off): injection-phase sweep, seconds after the zone first reads the row temperature */
            if (go) {
                o->injected = true, o->inj_t = t;
                g.arm_t = t;
                g.tripped = false;
                switch (fs->f) {
                case F_WELD:
                    sim_kiln_inject_fault(st, pc, fz, SIM_ZONE_FAULT_RELAY_WELDED);
                    if (fs->frac > 0.0f && fs->frac < 1.0f) { sim_kiln_inject_element_weak(st, pc, fz, fs->frac); g.elem_frac[fz] = fs->frac; }
                    break;
                case F_WELD_ALL: for (int i = 0; i < nzr; i++) sim_kiln_inject_fault(st, pc, i, SIM_ZONE_FAULT_RELAY_WELDED); break;
                case F_DEAD: sim_kiln_inject_element_weak(st, pc, fz, 0.0f); g.elem_frac[fz] = 0.0f; break;
                case F_K4_OPEN: for (int i = 0; i < nzr; i++) { sim_kiln_inject_element_weak(st, pc, i, 0.0f); g.elem_frac[i] = 0.0f; } break;
                case F_TC_OUT: st->tc_coupling[fz] = 1e-6f; sim_kiln_inject_fault(st, pc, fz, SIM_ZONE_FAULT_TC_DETACHED); break;
                case F_TC_SHORT: cmp.short_zone = fz; break;
                case F_LID: for (int i = 0; i < nzr; i++) pc->zone[i].extra_loss_w_per_c += fs->tcd_step_c; break; /* tcd_step_c = W/C per zone */
                case F_TCD:
                    cmp.tcd.on = true, cmp.tcd.kind = fs->tcd_kind, cmp.tcd.step_c = fs->tcd_step_c, cmp.tcd.dur = fs->tcd_dur_s, cmp.tcd.zmask = fs->tcd_zmask, cmp.tcd.period = fs->tcd_period_s;
                    cmp.tcd.amb_c = pc->zone[fz].plant.ambient_c, cmp.tcd.t0 = cmp.tick + 1; /* from the next reading */
                    break;
                case F_HALF: sim_kiln_inject_element_weak(st, pc, fz, 0.5f); g.elem_frac[fz] = 0.5f; break;
                case F_TC_FROZEN: case F_TC_FROZEN_NOISY: case F_TC_STICK10: cmp.frz_zone = fz, cmp.frz_c = cmp.raw[fz], cmp.frz_noise = (fs->f == F_TC_FROZEN_NOISY || fs->f == F_TC_STICK10) ? 0.3f : 0.0f, cmp.frz_rng = 99u, cmp.frz_end = fs->f == F_TC_STICK10 ? cmp.tick + 10 : 0; break;
                default: break;
                }
            }
        }
        if (cmp.short_zone >= 0) { /* the head (terminal block outside the wall) sits at ~4 % of the chamber rise above room */
            const int fz = cmp.short_zone;
            cmp.head_c = pc->zone[fz].plant.ambient_c + 0.04f * (st->zone[fz].sensor_node_c - pc->zone[fz].plant.ambient_c);
        }
        for (int i = 0; i < nzr; i++) fr_ring[i][tick % 128] = cmp.raw[i];
        if (o->injected && o->inj_tick == 0) o->inj_tick = tick;
        if (o->injected) {
            static const int fw[4] = {1, 5, 30, 120};
            for (int w = 0; w < 4; w++) {
                if (tick - o->inj_tick < fw[w]) continue;
                for (int i = 0; i < nzr; i++) {
                    const float a = fr_ring[i][(tick - fw[w]) % 128], b = fr_ring[i][tick % 128];
                    if (isfinite(a) && isfinite(b) && a - b > o->fall_max[w]) o->fall_max[w] = a - b;
                }
            }
        }
        if (o->injected) {
            const int fz = fs->zone;
            for (int i = 0; i < nzr; i++) if (st->zone[i].sensor_node_c > o->s_max_inj_any) o->s_max_inj_any = st->zone[i].sensor_node_c;
            float s = st->zone[fz].sensor_node_c, e = st->zone[fz].element_c;
            if (fs->f == F_WELD_ALL || fs->f == F_K4_OPEN) { /* the hottest zone */
                for (int i = 0; i < nzr; i++) if (st->zone[i].sensor_node_c > s) { s = st->zone[i].sensor_node_c; e = st->zone[i].element_c; }
            }
            if (!cut) { if (s > o->s_max) o->s_max = s; if (e > o->e_max) o->e_max = e; }
            else { if (s > o->s_max_post) o->s_max_post = s; if (e > o->e_max_post) o->e_max_post = e; }
            if (g.tripped && !cut) {
                cut = true, cut_t = t;
                o->tripped = true, o->trip_t = g.first_trip_t - o->inj_t, o->trip_reason = g.first_reason, o->trip_zone = g.first_zone, o->trip_pico = g.first_pico, snprintf(o->trip_path, sizeof(o->trip_path), "%s", strstr(g.first_detail, "(rate") ? "rate" : strstr(g.first_detail, "current is flowing") ? "current" : strstr(g.first_detail, "possible welded") ? "margin" : "-");
                o->s_at_trip = s, o->e_at_trip = e, o->rd_at_trip = cmp.raw[fz];
                o->s_max_post = s, o->e_max_post = e;
                /* every trip opens K4 (an ESP guard trip asserts the main-fault line: Pico S6a): all heat off, the welds too */
                for (int i = 0; i < nzr; i++) {
                    if (st->fault[i] == SIM_ZONE_FAULT_RELAY_WELDED) sim_kiln_inject_fault(st, pc, i, SIM_ZONE_FAULT_NONE);
                    sim_kiln_inject_element_weak(st, pc, i, 0.0f);
                    g.elem_frac[i] = 0.0f;
                }
            }
        }
        if (g.cool_t0 > 1e17 && nseg >= 2 && sfe_cur_seg(S) == nseg - 1 && seg[nseg - 1].target_c < seg[nseg - 2].target_c) g.cool_t0 = t;
        if (cut && t - cut_t >= post_s) break;
        if (o->injected && !cut && t - o->inj_t > 8.0 * 3600.0) break;
        if (!more) {
            { sfe_probe_t pf; sfe_probe(&pf); if (pf.wzr_fin) o->t_fix = (double)pf.wzr_fin_t_s; for (int zi = 0; zi < NZ; zi++) o->coast_fc[zi] = pf.wzr_fin ? (double)pf.wzr_coast_fc[zi] : NAN; } /* weaktop: the executor ended the heating (production rule or the zero-excess variant) at this schedule time */
            if (cone_idx >= 0 && (!fs || fs->f == F_TCD)) {
                /* the schedule ended: this is the end of the hold (free cool: heat off). Score it, then step the plant with no heat for the tail. */
                if (!ended) {
                    ended = true, o->t_end = t, tail_end_t = t + 3600.0;
                    for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) o->cone_end[n][i] = cone_offset(cone_idx, hw[n][i].f[cone_idx], finish_rate); for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) o->fx_end[n][i] = hw[n][i].f[s_wt_xc >= 0 ? s_wt_xc : cone_idx];
                }
                float du[SFE_MAX_ZONES] = {0};
                for (double tt = t; ; tt += 1.0) {
                    if (tt >= tail_end_t - 0.5 && !tail_done) {
                        tail_done = true, o->cone_ok = true;
                        for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) o->cone_tail[n][i] = cone_offset(cone_idx, hw[n][i].f[cone_idx], finish_rate) - o->cone_end[n][i];
                    }
                    if (tail_done && !tail2) {
                        bool below = true;
                        for (int i = 0; i < nzr; i++) if (st->zone[i].sensor_node_c >= (float)(peak_target - 150.0)) below = false;
                        if (below || tt - o->t_end > WT_TAIL_CAP_S) {
                            tail2 = true, o->t_floor = below ? tt : -1.0;
                            for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) o->fx_tail[n][i] = hw[n][i].f[s_wt_xc >= 0 ? s_wt_xc : cone_idx];
                        }
                    }
                    if (tail2) break;
                    sim_kiln_step(st, pc, du, 1.0f);
                    for (int i = 0; i < nzr; i++) {
                        const float q = sim_max31856_quantize_tc(sim_kiln_reading_c(st, pc, i));
                        const float rdv = cmp_hook(&cmp, i, q, 1.0f);
                        cnode[i] += (0.5 * (double)sim_kiln_element_c(st, i) + 0.5 * (double)st->zone[i].load_c - cnode[i]) / 120.0;
                        heatwork_accumulate(&hw[0][i], st->zone[i].sensor_node_c, true, 1.0f, true);
                        heatwork_accumulate(&hw[1][i], cmp.raw[i], isfinite(cmp.raw[i]), 1.0f, true);
                        heatwork_accumulate(&hw[2][i], (float)cnode[i], true, 1.0f, true);
                        heatwork_accumulate(&hw[3][i], st->zone[i].load_c, true, 1.0f, true);
                        heatwork_accumulate(&hw[4][i], rdv, isfinite(rdv), 1.0f, true);
                    }
                }
                if (!tail_done) {
                    tail_done = true, o->cone_ok = true;
                    for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) o->cone_tail[n][i] = cone_offset(cone_idx, hw[n][i].f[cone_idx], finish_rate) - o->cone_end[n][i];
                }
                break;
            }
            /* the schedule ended with the fault undetected: the executor is done (no ESP guards), the plant keeps running
             * (a weld keeps heating) and the Pico keeps watching, for up to 2 h */
            if (o->injected && !cut) {
                const int fz = fs->zone;
                float zsp[SFE_MAX_ZONES], zrd[SFE_MAX_ZONES], zdu[SFE_MAX_ZONES] = {0}, du[SFE_MAX_ZONES] = {0};
                bool zre[SFE_MAX_ZONES] = {0};
                for (int i = 0; i < nzr; i++) zsp[i] = g.sp[i];
                for (int k = 0; k < 7200 && !g.tripped; k++) {
                    sim_kiln_step(st, pc, du, 1.0f);
                    for (int i = 0; i < nzr; i++) {
                        float q = sim_max31856_quantize_tc(sim_kiln_reading_c(st, pc, i));
                        zrd[i] = cmp_hook(&cmp, i, q, 1.0f);
                        if (cmp.mode == CMP_FIXED) { /* the session is over: step the production lead here, same estimator and tau */
                            zrd[i] = tc_lag_comp_step(&cmp.st[i], cmp.tau_s, q, isfinite(q), 1.0f, NULL);
                            cmp.lead[i] = cmp.st[i].corr_c;
                        }
                        zre[i] = false; /* nothing commanded: the executor is done (the CT sees a weld through g.st) */
                    }
                    for (int i = 0; i < nzr; i++) g.thermal_off[i] = true;
                    g.own_lead = true;
                    guard_trace(&g, (float)(g.t_now + 1.0), zsp, zrd, zdu, zre);
                    float s = st->zone[fz].sensor_node_c, e = st->zone[fz].element_c;
                    if (s > o->s_max) o->s_max = s;
                    if (e > o->e_max) o->e_max = e;
                }
                if (g.tripped) {
                    o->tripped = true, o->trip_t = g.first_trip_t - o->inj_t, o->trip_reason = g.first_reason, o->trip_zone = g.first_zone, o->trip_pico = g.first_pico, snprintf(o->trip_path, sizeof(o->trip_path), "%s", strstr(g.first_detail, "(rate") ? "rate" : strstr(g.first_detail, "current is flowing") ? "current" : strstr(g.first_detail, "possible welded") ? "margin" : "-");
                    o->s_at_trip = st->zone[fz].sensor_node_c, o->e_at_trip = st->zone[fz].element_c, o->rd_at_trip = cmp.raw[fz];
                    o->s_max_post = o->s_at_trip, o->e_max_post = o->e_at_trip;
                    for (int i = 0; i < nzr; i++) {
                        if (st->fault[i] == SIM_ZONE_FAULT_RELAY_WELDED) sim_kiln_inject_fault(st, pc, i, SIM_ZONE_FAULT_NONE);
                        sim_kiln_inject_element_weak(st, pc, i, 0.0f);
                    }
                    for (int k = 0; k < (int)post_s; k++) {
                        sim_kiln_step(st, pc, du, 1.0f);
                        if (st->zone[fz].sensor_node_c > o->s_max_post) o->s_max_post = st->zone[fz].sensor_node_c;
                        if (st->zone[fz].element_c > o->e_max_post) o->e_max_post = st->zone[fz].element_c;
                    }
                }
            }
            break;
        }
    }
    if (fs && (fs->f == F_TCD || fs->f == F_LID)) {
        o->rt_entries = s_tcd.rt_entries, o->rt_exits = s_tcd.rt_exits, o->first_rt_t = s_tcd.first_rt_t;
        { uint16_t he = 0, hl = 0; tc_hold_bank_counters(0x07u, &he, &hl); o->held_ev = (int)he, o->held_longest_s = (int)hl; }
        if (cut && cone_idx >= 0 && !o->cone_ok) { /* the run was cut by a trip: the offset after the post-trip free cool (heat work keeps accumulating, heat off) */
            for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) o->cone_end[n][i] = cone_offset(cone_idx, hw[n][i].f[cone_idx], finish_rate); for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) o->fx_end[n][i] = hw[n][i].f[s_wt_xc >= 0 ? s_wt_xc : cone_idx];
            for (int n = 0; n < 5; n++) for (int i = 0; i < nzr; i++) o->fx_tail[n][i] = o->fx_end[n][i];
            o->cone_ok = true, o->cone_cut = true;
        }
    }
    for (int k = 0; k < g.n_ev; k++) if (g.ev[k].t < (o->injected ? o->inj_t : 1e18)) o->false_trips++;
    o->ct_weld_delay = (o->injected && g.ct_weld_t >= 0.0) ? g.ct_weld_t - o->inj_t : -1.0;
    o->ct_dead_delay = (o->injected && g.ct_dead_t >= 0.0) ? g.ct_dead_t - o->inj_t : -1.0;
    for (int v = 0; v < G12_NVAR; v++) {
        o->ct12_delay[v] = -1.0;
        for (int zz = 0; zz < NZ; zz++) {
            const double ft = g.ct12.fire_t[v][zz];
            if (ft < 0.0) continue;
            if (o->injected && ft >= o->inj_t) { if (o->ct12_delay[v] < 0.0 || ft - o->inj_t < o->ct12_delay[v]) o->ct12_delay[v] = ft - o->inj_t; }
            else o->ct12_false[v]++;
        }
        s_ct12_false_tot[v] += o->ct12_false[v];
    }
    for (int zz = 0; zz < NZ; zz++) s_ct12_usable_s += g.ct12.usable_s[zz];
    s_ct12_runs++;
    if (o->t_at_peak_sp >= 0.0 && o->t_end > 0.0) o->hold_actual = o->t_end - o->t_at_peak_sp;
    { float mx = -1e9f; for (int i = 0; i < nzr; i++) if (rip_max[i] - rip_min[i] > mx) mx = rip_max[i] - rip_min[i]; o->s_ripple_p2p = mx; }
    o->g = g;
    sfe_close(S);
    sfe_fake_zone_cfg_clear();
}

/* ================================================================================================================
 * Parts
 * ================================================================================================================ */
static bool part_on(const char *p)
{
    const char *e = getenv("KILN_TUBE_PART");
    if (!e || !*e) return true; /* default (the host-test run): the whole study, about 25 s */
    if (!strcmp(e, "all")) return true;
    return strstr(e, p) != NULL;
}

/* tau of the tube vs temperature: analytic stages, plus a simulated 63 % step and a ramp lag through the plant's own pipeline */
static void tube_sim_response(const sim_plant_cfg_t *tp, float t0, float *t63, float *lag_100ch)
{
    sim_plant_cfg_t p;
    memset(&p, 0, sizeof(p));
    p.ambient_c = t0, p.thermal_mass_j_per_c = 1.0f;
    p.tube_model = tp->tube_model, p.tube_od_mm = tp->tube_od_mm, p.tube_wall_mm = tp->tube_wall_mm, p.tube_rho_kg_m3 = tp->tube_rho_kg_m3;
    p.tube_eps = tp->tube_eps, p.tube_h_conv_w_m2k = tp->tube_h_conv_w_m2k, p.tube_wire_d_mm = tp->tube_wire_d_mm, p.tube_wire_eps = tp->tube_wire_eps;
    sim_plant_state_t s;
    sim_plant_reset(&s, &p);
    const float step = 5.0f;
    *t63 = NAN;
    for (int k = 1; k <= 7200; k++) {
        s.element_c = t0 + step;
        sim_plant_step(&s, &p, 0.0f, 1.0f);
        if (s.sensor_c >= t0 + 0.632f * step) { *t63 = (float)k; break; }
    }
    /* ramp at 100 C/h passing through t0: start 2 h earlier, read the lag when the source crosses t0 */
    const double r = 100.0 / 3600.0;
    p.ambient_c = t0 - 200.0f;
    sim_plant_reset(&s, &p);
    *lag_100ch = NAN;
    for (int k = 1; k <= 7200; k++) {
        double src = (double)(t0 - 200.0f) + r * k;
        s.element_c = (float)src;
        sim_plant_step(&s, &p, 0.0f, 1.0f);
        if (src >= (double)t0) { *lag_100ch = (float)((src - (double)s.sensor_c) / r); break; }
    }
}
static void part_tau(void)
{
    printf("\n## Part 1: tube time constant vs temperature\n");
    static const struct { const char *name; float od, wall, wire; } tubes[] = {
        {"10 mm OD / 1.5 mm wall / 14 AWG wires", 10.0f, 1.5f, 1.63f},
        {"13 mm OD / 2 mm wall / 2.0 mm wires (owner preset, calibrated)", 13.0f, 2.0f, 2.0f},
        {"13 mm OD / 2 mm wall / 8 AWG wires", 13.0f, 2.0f, 3.26f},
        {"17 mm OD / 2.5 mm wall / 8 AWG wires", 17.0f, 2.5f, 3.26f},
    };
    static const float temps[] = {20, 50, 120, 300, 600, 900, 1100, 1250};
    for (int k = 0; k < 4; k++) {
        sim_plant_cfg_t p;
        memset(&p, 0, sizeof(p));
        sim_tube_defaults(&p);
        p.tube_od_mm = tubes[k].od, p.tube_wall_mm = tubes[k].wall, p.tube_wire_d_mm = tubes[k].wire;
        printf("\n%s\n\n| T (C) | tau wall (s) | tau wires (s) | tau_eff = sum (s) | sim 63%% step (s) | sim ramp lag at 100 C/h (s) |\n|---|---|---|---|---|---|\n", tubes[k].name);
        for (size_t i = 0; i < sizeof(temps) / sizeof(temps[0]); i++) {
            float tw = sim_tube_tau_wall_s(&p, temps[i]), tb = sim_tube_tau_wire_s(&p, temps[i]), t63, lag;
            tube_sim_response(&p, temps[i], &t63, &lag);
            printf("| %.0f | %.0f | %.0f | %.0f | %.0f | %.0f |\n", (double)temps[i], (double)tw, (double)tb, (double)(tw + tb), (double)t63, (double)lag);
        }
    }
}

static const char *esp_reason_name(int r)
{
    static const char *n[] = {"-", "G1 heating failed", "G2 wrong direction", "G3 runaway", "G4 drift", "G5 max temp", "G6 min temp",
                              "G7 sensor invalid", "G7 frozen", "G8 cross-zone", "relay stalled", "?"};
    return (r >= 0 && r < NREASON) ? n[r] : "?";
}
static const char *pico_reason_name(int r)
{
    switch (r) {
    case 1: return "S1 abs max";
    case 2: return "S2 over setpoint";
    case 3: return "S3 load stuck on (CT)";
    case 5: return "S5 sensor";
    case 9: return "S8 rate";
    case 10: return "S9 ineffective";
    case 12: return "S11 frozen";
    case 13: return "S12 enclosure";
    default: return "S?";
    }
}
static void print_trips(const gctx_t *g, double before_t)
{
    int n = 0;
    for (int k = 0; k < g->n_ev && n < (getenv("KILN_FTC_ATTR") ? 64 : 6); k++) {
        if (g->ev[k].t >= before_t) continue;
        printf("    false trip t=%.0f s (%.2f h) %s zone %d: %s -- %s [true sensor node %.0f %.0f %.0f C]\n", g->ev[k].t, g->ev[k].t / 3600.0, g->ev[k].pico ? "PICO" : "ESP", g->ev[k].zone,
               g->ev[k].pico ? pico_reason_name(g->ev[k].reason) : esp_reason_name(g->ev[k].reason), g->ev[k].detail, (double)g->ev[k].true_c[0], (double)g->ev[k].true_c[1], (double)g->ev[k].true_c[2]);
        n++;
    }
}

static bool cfg_on(int ci)
{
    const char *e = getenv("KILN_TUBE_CFG"); /* comma list of config indices; default all */
    if (!e || !*e) return true;
    char b[8];
    snprintf(b, sizeof(b), "%d", ci);
    for (const char *p = e; *p;) {
        if (!strncmp(p, b, strlen(b)) && (p[strlen(b)] == ',' || p[strlen(b)] == '\0')) return true;
        p = strchr(p, ',');
        if (!p) break;
        p++;
    }
    return false;
}

static void part_at(void)
{
    printf("\n## Part 2/3a: calibration and the all-zones autotune per configuration\n");
    for (int ci = 0; ci < NCFG; ci++) {
        if (!cfg_on(ci)) continue;
        printf("\n### %s\n", k_cfgs[ci].name);
        run_autotune(ci);
    }
    printf("\n| config | state | T_test | dwell s | first response own-relay->+1C (s) bot/mid/top (raw) | k' x1e3 bot/mid/top | first Kp bot/mid/top | bring-up trips (ESP/Pico) | first trip | reason |\n|---|---|---|---|---|---|---|---|---|---|\n");
    for (int ci = 0; ci < NCFG; ci++) {
        const at_out_t *a = &s_at_out[ci];
        if (!a->ran) continue;
        int ne = 0, np = 0;
        for (int k = 0; k < a->g.n_ev; k++) { if (a->g.ev[k].pico) np++; else ne++; }
        char first[160] = "-";
        if (a->g.n_ev > 0) snprintf(first, sizeof(first), "%.0f s %s z%d", a->g.ev[0].t, a->g.ev[0].pico ? pico_reason_name(a->g.ev[0].reason) : esp_reason_name(a->g.ev[0].reason), a->g.ev[0].zone);
        printf("| %s | %d flags 0x%03X | %.0f | %u | %.0f (%.0f) / %.0f (%.0f) / %.0f (%.0f) | %.3f / %.3f / %.3f | %.4f / %.4f / %.4f | %d / %d | %s | %s |\n", k_cfgs[ci].name, (int)a->o.state,
               (unsigned)a->o.flags, (double)a->o.t_test_c, (unsigned)a->o.dwell_s, (double)a->l_meas[0], (double)a->l_raw[0], (double)a->l_meas[1], (double)a->l_raw[1],
               (double)a->l_meas[2], (double)a->l_raw[2], 1e3 * (double)a->k_est[0], 1e3 * (double)a->k_est[1], 1e3 * (double)a->k_est[2], (double)a->kp_first[0],
               (double)a->kp_first[1], (double)a->kp_first[2], ne, np, first, a->o.reason);
    }
    for (int ci = 0; ci < NCFG; ci++) {
        const at_out_t *a = &s_at_out[ci];
        if (!a->ran) continue;
        if (a->g.n_ev) { printf("  %s bring-up trips:\n", k_cfgs[ci].name); print_trips(&a->g, 1e18); }
        printf("  %s at 25 min: setpoint %.1f, raw readings %.1f / %.1f / %.1f, mean relay duty %.3f / %.3f / %.3f\n", k_cfgs[ci].name, (double)a->g.sp1500, (double)a->g.raw1500[0], (double)a->g.raw1500[1], (double)a->g.raw1500[2],
               a->g.duty1500[0] / 1500.0, a->g.duty1500[1] / 1500.0, a->g.duty1500[2] / 1500.0);
        printf("  %s worst raw rise after heat-off per zone: %.1f C at %.0f s / %.1f C at %.0f s / %.1f C at %.0f s\n", k_cfgs[ci].name, (double)a->g.off_rise_max[0],
               (double)a->g.off_rise_at_s[0], (double)a->g.off_rise_max[1], (double)a->g.off_rise_at_s[1], (double)a->g.off_rise_max[2], (double)a->g.off_rise_at_s[2]);
        printf("  %s dwell end: relay h (3 sigma of 10 s zone-mean first differences) on the controller reading %.2f C, on raw %.2f C\n", k_cfgs[ci].name,
               (double)a->g.h_cmp, (double)a->g.h_raw);
    }
    /* identification vs truth at T_test (the plant's own frequency-response truth, tube poles included) */
    printf("\n| config | zone | kind | K id / true | tau id (s) | L id (s) / L true (s) | Kp id / oracle | Ti id / oracle | tube tau_eff at T_test (s) |\n|---|---|---|---|---|---|---|---|---|\n");
    for (int ci = 0; ci < NCFG; ci++) {
        const at_out_t *a = &s_at_out[ci];
        if (a->o.state != AUTOTUNE_ENGINE_DONE) continue;
        double u[3];
        sim_kiln_cfg_t pc = a->plant;
        for (int z = 0; z < NZ; z++) pc.zone[z].plant.heater_power_w /= (float)m1_ct_of_t(1105.0);
        if (!m1_hold_u(&pc, (double)a->o.t_test_c, u)) continue;
        float hold[3] = {(float)fmin(u[0], 0.99), (float)fmin(u[1], 0.99), (float)fmin(u[2], 0.99)};
        sim_kiln_linearisation_t lin;
        if (!sim_kiln_linearise(&pc, NULL, hold, &lin)) continue;
        for (int z = 0; z < NZ; z++) {
            const az_result_t *r = &a->o.res[z];
            const double ktrue = ((double)a->o.t_test_c - (double)s_own.ambient_c) / u[z];
            const sim_plant_cfg_t *pz = &pc.zone[z].plant;
            float te = pz->tube_model ? sim_tube_tau_wall_s(pz, a->o.t_test_c) + sim_tube_tau_wire_s(pz, a->o.t_test_c) : 0.0f;
            printf("| %s | %d | %d | %.0f / %.0f | %.0f | %.0f / %.0f | %.4f / %.4f | %.0f / %.0f | %.0f |\n", k_cfgs[ci].name, z, (int)r->kind, (double)r->k, ktrue, (double)r->tau_s,
                   (double)r->l_s, (double)lin.l_u_own_s[z], (double)r->kp, a->o.kp_or[z], (double)r->ti_s, a->o.ti_or[z], (double)te);
        }
    }
}

/* the schedules */
static float cone_c(const char *label)
{
    float t = NAN;
    if (cone_table_temp_c_for_cone(label, &t) != CONE_TABLE_OK) return NAN;
    return t;
}
static int cone_index(const char *label)
{
    for (int i = 0; i < cone_table_count(); i++) if (!strcmp(cone_table_get(i)->cone_label, label)) return i;
    return -1;
}
/* Peak target designed the way sim_witness does it (copied from sim_witness.c plan_segs / forecast_end_f / design_peak, static there): the
 * model forecast F of the cone at the end of the plan (ramp to the peak at 60 C/h, then `hold_min`) is exactly 1, i.e. the plan lands on the
 * cone's equivalent at the end of the hold. The plan's fast part (200/100 C/h) is sim_witness's own; the forecast is insensitive to it. */
static double design_forecast_f(int cone, double peak, double hold_min)
{
    witness_seg_t sg[3] = {{600.0f, 200.0f, 0.0f}, {(float)(peak - 100.0), 100.0f, 0.0f}, {(float)peak, 60.0f, (float)hold_min}};
    witness_fc_in_t in;
    memset(&in, 0, sizeof in);
    in.seg = sg, in.n = 3, in.start_c = 20.0f, in.peak_idx = 2, in.peak_hold_min = (float)hold_min, in.fast_rate_c_hr = 60.0f;
    return witness_forecast_f(cone, 0.0, 0.0, 0.0, &in);
}
static double design_peak(int cone, double hold_min)
{
    double lo = 900.0, hi = 1500.0;
    for (int i = 0; i < 50; i++) {
        const double m = 0.5 * (lo + hi);
        if (design_forecast_f(cone, m, hold_min) < 1.0) lo = m; else hi = m;
    }
    return 0.5 * (lo + hi);
}
/* ramps: [candle 80 C/h to 120 C, 1 h], fast_rate to peak - 100, 60 C/h to the peak, hold_s at the peak, then (cool_c_h > 0) a programmed cool to 600 C */
static int sched_build(bool candle, float fast_rate, float peak, float hold_s, double cool_c_h, sfe_seg_t *s)
{
    int n = 0;
    if (candle) s[n++] = (sfe_seg_t){80.0f, 120.0f, 3600.0f};
    s[n++] = (sfe_seg_t){fast_rate, peak - 100.0f, 0.0f};
    s[n++] = (sfe_seg_t){60.0f, peak, hold_s};
    if (cool_c_h > 0.0) s[n++] = (sfe_seg_t){(float)cool_c_h, 600.0f, 0.0f};
    return n;
}
/* the cone-table arms: 0 = hold 0 at the chart temperature (the schedule ends), 1 = 10 min hold, peak designed so F = 1 at its end,
 * 2 = legacy (chart temperature PLUS a 600 s hold, programmed 500 C/h cool unless COOL is set): over-fires by construction */
static int sched_cone(const char *label, bool candle, float fast_rate, int arm, float *peak_out, sfe_seg_t *s)
{
    float pk = cone_c(label);
    float hold = 0.0f;
    double cool = s_cool_c_h;
    if (arm == 1 || arm == 3) { pk = (float)design_peak(cone_index(label), 10.0); hold = 600.0f; }
    if (arm == 2) { hold = 600.0f; if (cool <= 0.0) cool = 500.0; }
    if (peak_out) *peak_out = pk;
    return sched_build(candle, fast_rate, pk, hold, cool, s);
}
/* the fault parts: the chart-temperature peak held for 1 h, then the old programmed 500 C/h cool (explicit: their timing, an undetected
 * stuck-on after the hold, was measured against it) */
static int sched_fault(const char *label, float fast_rate, sfe_seg_t *s)
{
    return sched_build(false, fast_rate, cone_c(label), 3600.0f, 500.0, s);
}

/* "G3 x4, S1 x10" for the trips in [t0, t1) */
static void trip_summary(const gctx_t *g, double t0, double t1, char *out, size_t cap)
{
    int ce[NREASON] = {0}, cp[NPREASON] = {0}, n = 0;
    for (int k = 0; k < g->n_ev; k++) {
        if (g->ev[k].t < t0 || g->ev[k].t >= t1) continue;
        n++;
        if (g->ev[k].pico) { if (g->ev[k].reason >= 0 && g->ev[k].reason < NPREASON) cp[g->ev[k].reason]++; }
        else if (g->ev[k].reason >= 0 && g->ev[k].reason < NREASON) ce[g->ev[k].reason]++;
    }
    size_t w = 0;
    out[0] = 0;
    if (!n) { snprintf(out, cap, "0"); return; }
    for (int r = 0; r < NREASON; r++) if (ce[r] && w < cap) w += (size_t)snprintf(out + w, cap - w, "%s%s x%d", w ? ", " : "", esp_reason_name(r), ce[r]);
    for (int r = 0; r < NPREASON; r++) if (cp[r] && w < cap) w += (size_t)snprintf(out + w, cap - w, "%sPico %s x%d", w ? ", " : "", pico_reason_name(r), cp[r]);
}

/* Part 2a/3b. The cone result is scored at the END OF THE HOLD (the schedule ends, or its programmed cool would start), against the 60 C/h
 * no-hold reference, on four nodes: S (true field), the measured reading, @C (cone node), @L (load node). The cooling tail (heat off, 60 min
 * after) is its own column. Over-fire and under-fire both matter: the target is within CONE_TARGET_BAND. */
#define CONE_TARGET_BAND 0.35
static void part_guards_cones(void)
{
    printf("\n## Part 2a/3b: firings with the accepted gains: false trips, cone result at the end of the hold\n");
    static const struct { const char *cone; bool candle; float rate; } fz[] = {{"06", true, 150.0f}, {"04", false, 300.0f}, {"6", false, 150.0f}, {"10", true, 100.0f}};
    static const char *const arm_name[5] = {"hold 0", "hold 10", "legacy (over-fires by construction)", "hold 10 plain (control, all-zones hold clock)", "hold 0 witness (1 s dwell)"};
    int arms[5], narms = 0;
    arms[narms++] = 0, arms[narms++] = 1, arms[narms++] = 3, arms[narms++] = 4;
    if (s_sched_legacy) arms[narms++] = 2;
    if (s_cool_c_h > 0.0) printf("\n(a programmed cool at %.0f C/h to 600 C follows the hold: KILN_TUBE_COOL_C_PER_H; the cooling-tail column then includes its first 60 min)\n", s_cool_c_h);
    else printf("\n(the schedule ends at the hold: free cool, heat off; the cooling tail is the extra cones in the 60 min after)\n");
    printf("\nOffsets are cones vs the 60 C/h, no-hold reference, bottom / middle / top zone, at the end of the hold. \"S\" = true field (tip node), \"meas\" = the thermocouple reading, \"@C\" = cone node (120 s lag of the mean of element and load, as sim_witness builds it), \"@L\" = load node. Hold = seconds from the setpoint reaching the peak to the end. S60 over = max over zones of the 60 s mean of S above the programmed peak; ripple = S peak to peak around its 60 s mean.\n");
    printf("\n| config | cone | arm | peak (C) | reached | S | meas | @C | @L | cooling tail S (60 min) | hold (s) | S60 over peak (C) | ripple p2p (C) | false trips, heating | false trips, controlled cool | first false trip | max true S (C) | max raw+lead (C) |\n|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    for (int ci = 0; ci < NCFG; ci++) {
        const at_out_t *a = &s_at_out[ci];
        if (!a->ran) continue;
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        if (!gains_for(ci, z, &fz_on)) { printf("| %s | (no accepted gains) |\n", k_cfgs[ci].name); continue; }
        double worst_over[5] = {-9.0, -9.0, -9.0, -9.0, -9.0}, worst_under[5] = {9.0, 9.0, 9.0, 9.0, 9.0}; /* per arm, S, over all cones and zones */
        for (size_t k = 0; k < sizeof(fz) / sizeof(fz[0]); k++) {
            for (int ai = 0; ai < narms; ai++) {
                const int arm = arms[ai];
                sfe_seg_t seg[6];
                float pk;
                int ns = sched_cone(fz[k].cone, fz[k].candle, fz[k].rate, arm, &pk, seg);
                fire_out_t o;
                s_dwell1s_seg = (arm == 4) ? ns - 1 : -1; /* arm 4: hold 0 as a witness 1 s dwell, the gate and the hold clock run */
                s_witness_seg = (arm == 1 || arm == 4) ? ns - 1 : -1; /* arm 1: the peak hold is the witness segment (no programmed cool in the default run: the last segment) */
                if ((arm == 1 || arm == 4) && s_cool_c_h > 0.0) s_witness_seg = ns - 2;
                firing(&k_cfgs[ci], z, fz_on, seg, ns, NULL, 0.0, cone_index(fz[k].cone), 60.0, &o);
                s_witness_seg = -1, s_dwell1s_seg = -1;
                TEST_CHECK(o.g.esp_by[THERMAL_GUARD_TRIP_RUNAWAY] == 0, "M4: no guard 3 false trip in a healthy cone firing with the production response-time / full-power-rate mapping");
                char first[120] = "-", sh[160], sc[160];
                if (o.g.n_ev) snprintf(first, sizeof(first), "%.1f h %s z%d", o.g.ev[0].t / 3600.0, o.g.ev[0].pico ? pico_reason_name(o.g.ev[0].reason) : esp_reason_name(o.g.ev[0].reason), o.g.ev[0].zone);
                trip_summary(&o.g, -1.0, o.g.cool_t0, sh, sizeof(sh));
                trip_summary(&o.g, o.g.cool_t0, 1e18, sc, sizeof(sc));
                printf("| %s | %s | %s | %.1f | %s | %+.2f / %+.2f / %+.2f | %+.2f / %+.2f / %+.2f | %+.2f / %+.2f / %+.2f | %+.2f / %+.2f / %+.2f | %+.2f / %+.2f / %+.2f | %.0f | %+.1f | %.1f | %s | %s | %s | %.0f | %.0f |\n",
                       k_cfgs[ci].name, fz[k].cone, arm_name[arm], (double)pk, o.cone_ok ? "yes" : "NO", o.cone_end[0][0], o.cone_end[0][1], o.cone_end[0][2], o.cone_end[1][0],
                       o.cone_end[1][1], o.cone_end[1][2], o.cone_end[2][0], o.cone_end[2][1], o.cone_end[2][2], o.cone_end[3][0], o.cone_end[3][1], o.cone_end[3][2], o.cone_tail[0][0],
                       o.cone_tail[0][1], o.cone_tail[0][2], o.hold_actual, (double)o.s_mean60_over, (double)o.s_ripple_p2p, sh, sc, first, (double)o.s_max_any, (double)o.g5_max);
                if (s_verbose && o.g.n_ev) print_trips(&o.g, 1e18);
                if (!o.cone_ok) { TEST_CHECK(false, "cone run did not reach the end of its hold"); continue; }
                for (int zi = 0; zi < NZ; zi++) {
                    if (o.cone_end[0][zi] > worst_over[arm]) worst_over[arm] = o.cone_end[0][zi];
                    if (o.cone_end[0][zi] < worst_under[arm]) worst_under[arm] = o.cone_end[0][zi];
                }
                /* the landing check: the owner preset, bare and the tube with the configured tau 60, arms hold 0 and hold 10 */
                if (arm == 1 && (ci == 0 || ci == 2)) {
                    char hm[160];
                    snprintf(hm, sizeof(hm), "cone %s hold 10, %s: the hold took %.0f s wall (590..660 s)", fz[k].cone, k_cfgs[ci].name, o.hold_actual);
                    /* lower bound 590, not 600: hold_actual counts from the first tick the setpoint is within 0.01 C of the peak to the end tick, 1 s ticks, so a 600 s hold reads 598-599 (measurement convention) */
                    TEST_CHECK(o.hold_actual >= 590.0 && o.hold_actual <= 660.0, hm);
                }
                if ((arm == 0 || arm == 1 || arm == 4) && (ci == 0 || ci == 2)) {
                    const double band = CONE_TARGET_BAND;
                    char msg[160];
                    for (int zi = 0; zi < NZ; zi++) {
                        snprintf(msg, sizeof(msg), "cone %s %s, %s, zone %d: S offset %+.2f at the end of the hold within +-%.2f cone", fz[k].cone, arm_name[arm], k_cfgs[ci].name, zi, o.cone_end[0][zi], band);
                        TEST_CHECK(fabs(o.cone_end[0][zi]) <= band, msg);
                    }
                }
            }
        }
        for (int ai = 0; ai < narms; ai++) printf("  %s, arm %s: worst over-fire %+.2f cone, worst under-fire %+.2f cone (S, all zones and cones)\n", k_cfgs[ci].name, arm_name[arms[ai]], worst_over[arms[ai]], worst_under[arms[ai]]);
        if (ci == 0 || ci == 2) {
            /* g4cool: a programmed cool faster than the kiln can cool with the heat off (500 C/h from cone 06) leaves every zone above the falling
             * setpoint with zero duty; that is not guard 4's drift (the heat is already off), so it must not trip. Fixed rate, one cone, in the default run. */
            sfe_seg_t cs[6];
            const int cn = sched_build(true, 150.0f, cone_c("06"), 0.0f, 500.0, cs);
            fire_out_t co;
            firing(&k_cfgs[ci], z, fz_on, cs, cn, NULL, 0.0, cone_index("06"), 60.0, &co);
            printf("  %s: cone 06, programmed 500 C/h cool: guard 4 trips %d (all trips %d)\n", k_cfgs[ci].name, co.g.esp_by[THERMAL_GUARD_TRIP_DRIFT], co.g.n_ev);
            TEST_CHECK(co.cone_ok, "g4cool: the cone 06 firing with a programmed 500 C/h cool reached the end of its hold");
            TEST_CHECK(co.g.esp_by[THERMAL_GUARD_TRIP_DRIFT] == 0, "g4cool: no guard 4 trip while a programmed 500 C/h cool outruns the kiln's natural cooling with the heat off");
            {   /* g4cool M2: a 500 C/h cool from cone 10 down to 800 C followed by a 30 min hold there: the hold must wait for the zones to come down and then run its full length */
                sfe_seg_t hs[6];
                int hn = sched_build(false, 150.0f, cone_c("10"), 0.0f, 0.0, hs);
                hs[hn++] = (sfe_seg_t){500.0f, 800.0f, 1800.0f};
                fire_out_t ho;
                firing(&k_cfgs[ci], z, fz_on, hs, hn, NULL, 0.0, -1, 60.0, &ho);
                const double after_sp = ho.t_run_end - ho.t_sp_final; /* from the setpoint reaching 800 C to the end of the run */
                printf("  %s: cone 10, 500 C/h cool to 800 C then a 30 min hold: guard 4 trips %d (all trips %d), the setpoint reached 800 C at %.0f s, the run ended %.0f s later (hold 1800 s: the hold waited %.0f s)\n",
                       k_cfgs[ci].name, ho.g.esp_by[THERMAL_GUARD_TRIP_DRIFT], ho.g.n_ev, ho.t_sp_final, after_sp, after_sp - 1800.0);
                TEST_CHECK(ho.g.esp_by[THERMAL_GUARD_TRIP_DRIFT] == 0, "g4cool: no guard 4 trip in a 500 C/h cool followed by a hold");
                TEST_CHECK(ho.t_sp_final > 0.0 && after_sp >= 1800.0 - 2.0, "g4cool: the hold after the too-fast cool ran its full length");
            }
        }
    }
}

/* The size_3h_3z preset with its bottom element at 0.80 power, bootstrap gains. Arms: hold 10 as a witness segment (hold clock B2), hold 10 plain (all-zones clock, the control), hold 0 as
 * a witness 1 s dwell (the gate and hold clock run in a 0-minute dwell, which the plain hold-0 arm of the cone part never exercised: the sim builds no dwell phase for it), hold 0 plain 1 s dwell.
 * Reports per-zone S offsets: the weak zone is the one the late zones used to wait for. reduced = cone 10 only, in the default run; the full part is KILN_TUBE_PART=weak. */
static void part_weak(bool reduced)
{
    const char *fe = getenv("KILN_TUBE_WEAK_FRAC"); /* default 0.80; 0.70 is the stalled-zone case outside the B2 package, report only */
    const float frac = fe ? (float)atof(fe) : 0.80f;
    printf("\n## Weak zone: size_3h_3z, bottom element at %.2f power%s\n", (double)frac, reduced ? " (reduced: cone 10 only; KILN_TUBE_PART=weak for all cones)" : "");
    static const struct { const char *cone; bool candle; float rate; } fz[] = {{"06", true, 150.0f}, {"04", false, 300.0f}, {"6", false, 150.0f}, {"10", true, 100.0f}};
    static const char *const an[6] = {"", "hold 10 witness (B2)", "", "hold 10 plain", "hold 0 witness (1 s dwell)", "hold 0 plain (1 s dwell)"};
    static const int arms[4] = {1, 3, 4, 5};
    printf("\n| cone | arm | hold (s) | S bottom / middle / top | trips |\n|---|---|---|---|---|\n");
    double over[6], under[6];
    for (int a = 0; a < 6; a++) over[a] = -9, under[a] = 9;
    for (size_t k = reduced ? 3 : 0; k < sizeof(fz) / sizeof(fz[0]); k++) {
        for (int ai = 0; ai < 4; ai++) {
            const int arm = arms[ai];
            sfe_seg_t seg[6];
            float pk;
            int ns = sched_cone(fz[k].cone, fz[k].candle, fz[k].rate, arm, &pk, seg);
            sfe_zone_t z[SFE_MAX_ZONES];
            for (int i = 0; i < NZ; i++) sfe_bootstrap_zone(pk, &z[i]);
            s_preset_name = "size_3h_3z", s_weak_zone = 0, s_weak_frac = frac;
            s_witness_seg = (arm == 1 || arm == 4) ? ns - 1 : -1;
            s_dwell1s_seg = (arm >= 4) ? ns - 1 : -1;
            static fire_out_t o;
            firing(&k_cfgs[0], z, false, seg, ns, NULL, 0.0, cone_index(fz[k].cone), 60.0, &o);
            s_preset_name = NULL, s_weak_zone = -1, s_witness_seg = -1, s_dwell1s_seg = -1;
            char tr[160];
            trip_summary(&o.g, -1.0, 1e18, tr, sizeof(tr));
            if (!o.cone_ok) { printf("| %s | %s | DID NOT FINISH | | %s |\n", fz[k].cone, an[arm], tr); continue; }
            printf("| %s | %s | %.0f | %+.2f / %+.2f / %+.2f | %s |\n", fz[k].cone, an[arm], o.hold_actual, o.cone_end[0][0], o.cone_end[0][1], o.cone_end[0][2], tr);
            for (int zi = 0; zi < NZ; zi++) {
                if (o.cone_end[0][zi] > over[arm]) over[arm] = o.cone_end[0][zi];
                if (o.cone_end[0][zi] < under[arm]) under[arm] = o.cone_end[0][zi];
            }
        }
    }
    for (int ai = 0; ai < 4; ai++) printf("  %s: worst over %+.2f, worst under %+.2f cone\n", an[arms[ai]], over[arms[ai]], under[arms[ai]]);
    /* honest limits: a kiln with one element at 80 % power lands the weak zone 0.27-0.39 cone LOW and the others on target (the schedule waits for it only until the median zone
     * has arrived), against +0.8 to +1.4 over with the all-zones clock. Over-fire must stay inside the 0.35 band; under-fire is checked against -0.45, not -0.35. */
    for (int ai = 0; ai < 4 && fabsf(frac - 0.80f) < 1e-6f; ai += 2) {
        const int arm = arms[ai == 0 ? 0 : 2];
        char msg[160];
        snprintf(msg, sizeof(msg), "weak zone 0.80, %s: worst over %+.2f within +0.35 cone", an[arm], over[arm]);
        TEST_CHECK(over[arm] <= 0.35, msg);
        snprintf(msg, sizeof(msg), "weak zone 0.80, %s: worst under %+.2f not below -0.45 cone", an[arm], under[arm]);
        TEST_CHECK(under[arm] >= -0.45, msg);
    }
}

static void part_low(void)
{
    printf("\n## Part 3c: low-temperature holds with the gains identified at T_test\n");
    const sfe_seg_t seg[] = {{80.0f, 120.0f, 3600.0f}, {150.0f, 200.0f, 3600.0f}, {150.0f, 300.0f, 3600.0f}, {150.0f, 600.0f, 1800.0f}};
    printf("\n| config | hold | worst reading overshoot, 60 s mean (C) | worst TRUE overshoot, 60 s mean (C) | 2nd-half raw p2p, 60 s mean (C) | tube tau_eff there (s) |\n|---|---|---|---|---|---|\n");
    for (int ci = 0; ci < NCFG; ci++) {
        const at_out_t *a = &s_at_out[ci];
        if (!a->ran) continue;
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        if (!gains_for(ci, z, &fz_on)) continue;
        fire_out_t o;
        firing(&k_cfgs[ci], z, fz_on, seg, 4, NULL, 0.0, -1, 60.0, &o);
        TEST_CHECK(o.g.esp_by[THERMAL_GUARD_TRIP_RUNAWAY] == 0, "M4: no guard 3 false trip in the low-temperature holds with the production mapping");
        sim_kiln_cfg_t c;
        own_defaults(k_cfgs[ci].tc);
        sim_kiln_preset_owner(&s_own, &c);
        for (int h = 0; h < o.n_holds; h++) {
            const float t = seg[h].target_c;
            const sim_plant_cfg_t *p = &c.zone[1].plant;
            float te = p->tube_model ? sim_tube_tau_wall_s(p, t) + sim_tube_tau_wire_s(p, t) : 0.0f;
            printf("| %s | %.0f C | %.1f | %.1f | %.1f | %.0f |\n", k_cfgs[ci].name, (double)t, (double)o.hold_over[h], (double)o.hold_over_true[h], (double)o.hold_p2p[h], (double)te);
        }
        if (o.g.n_ev) { printf("  %s: %d trips in the low-temperature run\n", k_cfgs[ci].name, o.g.n_ev); print_trips(&o.g, 1e18); }
    }
}

static void part_lead(void)
{
    printf("\n## Part 3d: reading error (true field minus reading) on the middle zone while ramping\n");
    static const float rates[] = {60.0f, 150.0f, 300.0f};
    printf("\n| config | rate (C/h) | T (C) | true - raw (C) | true - controller reading (C) |\n|---|---|---|---|---|\n");
    for (int ci = 1; ci < 4; ci++) {
        const at_out_t *a = &s_at_out[ci];
        if (!a->ran) continue;
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        if (!gains_for(ci, z, &fz_on)) continue;
        for (int k = 0; k < 3; k++) {
            sfe_seg_t seg[] = {{rates[k], 1260.0f, 300.0f}};
            fire_out_t o;
            firing(&k_cfgs[ci], z, fz_on, seg, 1, NULL, 0.0, -1, 60.0, &o);
            for (int j = 0; j < LEAD_N; j++)
                if (o.lead_t[j] > 0.0f) printf("| %s | %.0f | %.0f | %+.1f | %+.1f |\n", k_cfgs[ci].name, (double)rates[k], (double)o.lead_t[j], (double)o.lead_raw_err[j], (double)o.lead_cmp_err[j]);
        }
    }
}

/* g4ct pins (owner decision 2026-12-21): a full-power weld at the start of the programmed cool from a 600 C hold (tube, tau 60, guard 4 judged alone), for each current-sensor
 * class. A live sensor (it read on-current with the relay on, the executor's latch) shows the welded current: no grace, dev's time. No sensor, a sensor that read zero from the start
 * (never proven live) or one that died while the relay was cycling (the latch dropped after 30 s of relay-on time): the 10 minute grace, dev + 600 s. */
static double g4ct_weld_row(int cls, double dead_t, char *who, size_t cap)
{
    const int ci = 2;
    sfe_zone_t z[SFE_MAX_ZONES];
    bool fz_on;
    if (!s_at_out[ci].ran || !gains_for(ci, z, &fz_on)) { snprintf(who, cap, "no gains"); return -1.0; }
    sfe_seg_t seg[6];
    seg[0] = (sfe_seg_t){150.0f, 500.0f, 0.0f}, seg[1] = (sfe_seg_t){60.0f, 600.0f, 1800.0f}, seg[2] = (sfe_seg_t){500.0f, 100.0f, 0.0f};
    fault_spec_t fs = {F_WELD, 0, 0.0f, false, true, 1.0f};
    fire_out_t o;
    s_ct_class = cls, s_ct_dead_t = dead_t, s_g4only_pin = true;
    firing(&k_cfgs[ci], z, fz_on, seg, 3, &fs, 1800.0, -1, 60.0, &o);
    s_ct_class = 0, s_g4only_pin = false;
    if (!o.injected || !o.tripped) { snprintf(who, cap, "%s", o.injected ? "NOT DETECTED" : "not injected"); return -1.0; }
    snprintf(who, cap, "%s%s", o.trip_pico ? "PICO " : "ESP ", o.trip_pico ? pico_reason_name(o.trip_reason) : esp_reason_name(o.trip_reason));
    return o.trip_t;
}
static void part_g4ct_pins(void)
{
    printf("\n## g4ct: weld at the start of the 500 C/h cool from 600 C, by current-sensor class (tube, tau 60, guard 4 alone)\n");
    static const struct { int cls; double dead_t; const char *name; } rows[] = {
        {0, 0.0, "no sensor"}, {1, 0.0, "live sensor"}, {2, 1000.0, "live, died at 1000 s (latch dropped)"}, {3, 0.0, "sensor reads zero from the start"}};
    double d[4];
    for (int k = 0; k < 4; k++) {
        char who[48];
        d[k] = g4ct_weld_row(rows[k].cls, rows[k].dead_t, who, sizeof(who));
        printf("  g4ct weld row: %-40s detected by %s at +%.0f s\n", rows[k].name, who, d[k]);
    }
    /* pins (measured 2026-12-21): a live sensor showing the welded current: the current path (guard 3) at about +89 s. No sensor, a sensor that died while cycling or never read
     * on-current: guard 4 only, at dev + 600 s (the candidate 8 grace; dev about +735 s) = +1335 s, accepted by the owner (docs/SAFETY_CASE.md guard 4). */
    TEST_CHECK(d[1] > 60.0 && d[1] < 150.0, "g4ct: a weld with a live current sensor is caught by the current path within 150 s");
    TEST_CHECK(d[0] > 1300.0 && d[0] < 1400.0, "g4ct: a weld with no current sensor is caught by guard 4 at dev + 600 s (+1335 s)");
    TEST_CHECK(d[2] > 1300.0 && d[2] < 1400.0, "g4ct: a sensor that died while cycling (latch dropped) is judged as without a sensor: +1335 s");
    TEST_CHECK(d[3] > 1300.0 && d[3] < 1400.0, "g4ct: a sensor that never read current is judged as without a sensor: +1335 s");
}

/* g4cool: one zone welded on at the start of a programmed 500 C/h cool, from a 1250 C and from a 600 C hold: full power, half power (w 0.5) and w 0.2,
 * without and with the production CT path (KILN_TUBE_CT semantics). Which guard catches it, when (after the weld) and at what true temperature. */
static void part_weld_in_cool(void)
{
    printf("\n## Part 2b2: a zone welded on at the start of a programmed 500 C/h cool\n");
    printf("\n| config | cool from | weld fraction | CT | detected by | delay (s) | true field at trip (C) | element at trip (C) | reading at trip (C) | max true field after cut (C) | false trips before |\n|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    static const float fracs[3] = {1.0f, 0.5f, 0.2f};
    for (int ci = 0; ci < 3; ci += 2) {
        const at_out_t *a = &s_at_out[ci];
        if (!a->ran) continue;
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        if (!gains_for(ci, z, &fz_on)) continue;
        for (int w = 0; w < 2; w++) {
            for (int fi = 0; fi < 3; fi++) {
                for (int ct = 0; ct < 2; ct++) {
                    if (!getenv("KILN_TUBE_WELD_EXT") && (fi == 2 || (fi == 0 && ct == 1))) continue; /* default run: w 1.0 without CT, w 0.5 with and without; the full table (w 0.2, w 1.0 with CT) with KILN_TUBE_WELD_EXT=1 */
                    sfe_seg_t seg[6];
                    int ns;
                    if (w == 0) ns = sched_build(false, 150.0f, 1250.0f, 1800.0f, 500.0, seg);
                    else {
                        seg[0] = (sfe_seg_t){150.0f, 500.0f, 0.0f}, seg[1] = (sfe_seg_t){60.0f, 600.0f, 1800.0f}, seg[2] = (sfe_seg_t){500.0f, 100.0f, 0.0f};
                        ns = 3;
                    }
                    fault_spec_t fs = {F_WELD, 0, 0.0f, false, true, fracs[fi]};
                    fire_out_t o;
                    s_ct_force = ct != 0;
                    firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 1800.0, -1, 60.0, &o);
                    s_ct_force = false;
                    const char *from = w == 0 ? "1250 C" : "600 C";
                    if (!o.injected) { printf("| %s | %s | %.1f | %s | (not injected) |\n", k_cfgs[ci].name, from, (double)fracs[fi], ct ? "on" : "off"); continue; }
                    if (!o.tripped) { printf("| %s | %s | %.1f | %s | NOT DETECTED | - | max true %.0f | - | - | - | %d |\n", k_cfgs[ci].name, from, (double)fracs[fi], ct ? "on" : "off", (double)o.s_max, o.false_trips); continue; }
                    printf("| %s | %s | %.1f | %s | %s%s z%d | %.0f | %.0f | %.0f | %.0f | %.0f | %d |\n", k_cfgs[ci].name, from, (double)fracs[fi], ct ? "on" : "off", o.trip_pico ? "PICO " : "ESP ",
                           o.trip_pico ? pico_reason_name(o.trip_reason) : esp_reason_name(o.trip_reason), o.trip_zone, o.trip_t, (double)o.s_at_trip, (double)o.e_at_trip, (double)o.rd_at_trip,
                           (double)o.s_max_post, o.false_trips);
                    if (fi == 0) TEST_CHECK(o.tripped, "g4cool: a full-power weld at the start of a programmed cool is detected");
                }
            }
        }
    }
}

/* g4cool: guard 4 against a PARTIAL weld hiding behind the cooling exemption. Analytic plant (first order, K 2200 C, tau 14600 s = the owner-like kiln), one zone, heat
 * commanded off, a weld delivering the fraction w of full power: dT/dt = (Ta + K w - T) / tau, from 1250 C with the setpoint falling 500 C/h to 100 C and then held (the zone stays above the band for as long as the weld lasts); the REAL
 * thermal_guard_tick (all guards) at 10 s ticks. The guard's rate input: the exact model tau, a model tau x3 (a loose one), and no model (the slowest assumed tau).
 * Reports the time to the trip, or the time the zone entered the band (an honest cool never trips). */
static double partial_weld_trip_h(float w, float model_tau_s, float *t_out_c)
{
    const float K = 2200.0f, tau = 14600.0f, Ta = 20.0f, dt = 10.0f;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1400.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    thermal_guard_state_t s;
    thermal_guard_reset(&s);
    thermal_guard_input_t in;
    memset(&in, 0, sizeof(in));
    in.sensor_ok = true, in.dt_s = dt, in.commanded_duty = 0.0f;
    float T = 1250.0f, sp = 1250.0f;
    in.measurement_c = T, in.setpoint_c = sp;
    in.commanded_duty = 0.5f;
    (void)thermal_guard_tick(&s, &cfg, &in); /* settled */
    in.commanded_duty = 0.0f;
    for (long k = 1; k < 30 * 360; k++) {
        sp = fmaxf(100.0f, sp - 500.0f / 3600.0f * dt);
        T += (Ta + K * w - T) / tau * dt;
        in.measurement_c = T, in.setpoint_c = sp;
        in.natural_cool_rate_c_per_min = thermal_guard_natural_cool_rate(T, Ta, model_tau_s);
        if (thermal_guard_tick(&s, &cfg, &in)) { *t_out_c = T; return (double)k * dt / 3600.0; }
        if (T <= sp + 25.0f && sp <= 100.0f) { *t_out_c = T; return -(double)k * dt / 3600.0; }
    }
    *t_out_c = T;
    return 1e9;
}
static void part_partial_weld(void)
{
    printf("\n## Part 2b3: guard 4 time to trip with a partial weld during a programmed 500 C/h cool from 1250 C (analytic plant, K 2200 C, tau 14600 s; heat off, weld fraction w; the setpoint reaches 100 C at 2.3 h)\n");
    printf("\n| w | exact model | model tau x3 | no model (tau 43200 s) |\n|---|---|---|---|\n");
    static const float ws[] = {0.5f, 0.3f, 0.1f};
    double first_exact = 0.0;
    for (size_t k = 0; k < sizeof(ws) / sizeof(ws[0]); k++) {
        char col[3][48];
        const float taus[3] = {14600.0f, 3.0f * 14600.0f, 0.0f};
        for (int c = 0; c < 3; c++) {
            float tc;
            const double h = partial_weld_trip_h(ws[k], taus[c], &tc);
            if (c == 0 && k == 0) first_exact = h;
            if (h > 0.0 && h < 1e8) snprintf(col[c], sizeof(col[c]), "%.2f h at %.0f C", h, (double)tc);
            else snprintf(col[c], sizeof(col[c]), "none: in band at %.2f h", fabs(h));
        }
        printf("| %.1f | %s | %s | %s |\n", (double)ws[k], col[0], col[1], col[2]);
    }
    TEST_CHECK(first_exact > 0.0 && first_exact < 1.0, "g4cool: a half-power weld during a programmed cool trips guard 4 within an hour with the exact model");
}

/* KILN_TUBE_GMIX (atswing2 round 2 H1 study, default off): "GROUP=SOURCE,..." replaces one group of the gains a blind-thermocouple row uses by the same group from another stored result.
 * Groups: P (Kp and Ti), KP, TI, KT (feed-forward K and tau), L (feed-forward dead time). Sources: own (the configuration's own autotune), nom (the nominal tube tau 0 autotune), shadow (P only: the same run's
 * no-relay SIMC gains, shadow_kp / shadow_ti_s), for L a number of seconds, for P "kp/ti_s". Everything not named stays what the base selection gave. */
static void gmix_apply(int ci, sfe_zone_t z[SFE_MAX_ZONES])
{
    const char *e = getenv("KILN_TUBE_GMIX");
    if (!e || !*e) return;
    sfe_zone_t zo[SFE_MAX_ZONES], zn[SFE_MAX_ZONES];
    bool fo, fn;
    const bool ok_o = zones_from_at(&s_at_out[ci], zo, &fo), ok_n = s_at_out[1].ran && zones_from_at(&s_at_out[1], zn, &fn);
    (void)ok_o; (void)ok_n;
    char b[128];
    snprintf(b, sizeof(b), "%s", e);
    for (char *sv = NULL, *t = strtok_s(b, ",", &sv); t; t = strtok_s(NULL, ",", &sv)) {
        char g[8] = {0}, src[16] = {0};
        if (sscanf(t, "%7[A-Z]=%15s", g, src) != 2) continue;
        for (int i = 0; i < s_nzs; i++) {
            const sfe_zone_t *sz = !strcmp(src, "own") ? &zo[i] : &zn[i];
            const az_result_t *r = &s_at_out[ci].o.res[i];
            if (!strcmp(g, "P") && !strcmp(src, "shadow")) {
                if (isfinite(r->shadow_kp) && r->shadow_kp > 0.0f && isfinite(r->shadow_ti_s) && r->shadow_ti_s > 0.0f) { z[i].pid.kp = r->shadow_kp; z[i].pid.ki = r->shadow_kp / r->shadow_ti_s; }
            } else if (!strcmp(g, "P") && src[0] >= '0' && src[0] <= '9') { float kp = 0.0f, ti = 0.0f; if (sscanf(src, "%f/%f", &kp, &ti) == 2 && kp > 0.0f && ti > 0.0f) { z[i].pid.kp = kp; z[i].pid.ki = kp / ti; } }
            else if (!strcmp(g, "P")) { z[i].pid.kp = sz->pid.kp; z[i].pid.ki = sz->pid.ki; }
            else if (!strcmp(g, "KP")) { const float ti = z[i].pid.ki > 0.0f ? z[i].pid.kp / z[i].pid.ki : 1.0f; z[i].pid.kp = sz->pid.kp; z[i].pid.ki = sz->pid.kp / ti; }
            else if (!strcmp(g, "TI")) { z[i].pid.ki = sz->pid.ki > 0.0f ? z[i].pid.kp / (sz->pid.kp / sz->pid.ki) : z[i].pid.ki; }
            else if (!strcmp(g, "KT")) { z[i].ff_enabled = sz->ff_enabled; z[i].ff_k_dc = sz->ff_k_dc; z[i].ff_tau_s = sz->ff_tau_s; }
            else if (!strcmp(g, "L")) z[i].ff_dead_time_s = (src[0] >= '0' && src[0] <= '9') ? (float)atof(src) : sz->ff_dead_time_s;
        }
    }
}
/* g12study: a BLIND thermocouple while the heat is delivered: the zone's reading is frozen at its value at the injection (exact = bit-identical; +0.3 C noise = a reading that
 * wiggles, which defeats guard 7) while its element keeps its duty and the true field runs away. Injected at 300 C on the 150 C/h ramp and at 1200 C in a 1 h hold; each with the
 * production CT path off and on (CT on: the zone's CT reads on-current, the guard 3 inputs are filled; guards 1/2 must not change). One firing per row, the first trip opens K4.
 * The counterfactual "current present relieves guards 1/2" is impossible by construction (no guard input reads the notice) and is pinned by test_thermal_guard.c / the never-gates source scan. */
/* the nominal-gains pins of part_blind_tc ([0] bare, [1] tube; ramp, hold, 1150 C row); the G1QUICK tube rows share row [1] */
static const double k_blind_pin_t[2][3] = {{965, 0, 1039}, {1003, 0, 868}}, k_blind_pin_c[2][3] = {{424, 0, 1209}, {427, 0, 1203}};
static void part_blind_tc(void)
{
    printf("\n## Part 2b4 (g12study): blind thermocouple, element delivering heat, NOMINAL-GAINS reference tune (G1QUICK: the kiln's own autotune gains are the g1quick rows below; zone 0 reading frozen at the injection; 1200 C hold = 1 h hold, then a programmed 500 C/h cool)\n");
    printf("\n| config | reading | injected at | CT | detected by | delay (s) | true field at trip (C) | element at trip (C) | reading at trip (C) | max true field before the cut (C) | max true field after cut (C) | false trips before |\n|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    int cfgs[NCFG] = {0, 3};
    int ncfgs = 2;
    const bool g1q = getenv("KILN_G1Q_GAINS") != NULL || getenv("KILN_G1Q_CFGS") != NULL || getenv("KILN_G1Q_ROWS") != NULL; /* G1QUICK (default off): other plants / gains, no pins, no pass-fail checks (a study table) */
    if (getenv("KILN_G1Q_CFGS")) { /* comma list of config indices, default 0,3 */
        ncfgs = 0;
        for (const char *q = getenv("KILN_G1Q_CFGS"); *q && ncfgs < NCFG; q++) if (*q >= '0' && *q <= '9') cfgs[ncfgs++] = *q - '0';
    }
    static const struct { fault_t f; const char *rd; } kinds[] = {{F_TC_FROZEN, "frozen exact"}, {F_TC_FROZEN_NOISY, "frozen +0.3 C noise"}};
    static const struct { float at_c; bool at_peak; const char *name; } sc[] = {{300.0f, false, "300 C ramp"}, {0.0f, true, "1200 C hold (frozen at the hold start, reading = setpoint)"}, {1150.0f, false, "1150 C on the last ramp, then the 1200 C hold (reading 50 C low, duty high)"}};
    for (int cc = 0; cc < ncfgs; cc++) {
        const int ci = cfgs[cc];
        const at_out_t *a = &s_at_out[ci];
        if (!a->ran) continue;
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        /* ATSWING ruling 2026-12-24: the guards are judged with the nominal configuration's gains for every plant. Before the relay swing bar change the bare and tube autotunes ended in the swing guard and these
         * plants fell back to those gains (gains_for); now the relay finishes and their own relay gains (about twice the true Ku on the bare plant) would move the firing, which is not what this table measures. */
        /* KILN_TUBE_OWNGAINS=1 (atswing2 round 2 study, default off): the old fallback, the configuration's OWN autotuned gains first (gains_for). KILN_TUBE_GMIX swaps single stored quantities, see gmix_apply. */
        const bool own_gains = getenv("KILN_TUBE_OWNGAINS") != NULL, use_own = own_gains || g1q; /* G1QUICK rows use the own or KILN_G1Q_GAINS gains */
        if (use_own ? !gains_for(ci, z, &fz_on) : (!(ci != 1 && s_at_out[1].ran && zones_from_at(&s_at_out[1], z, &fz_on)) && !gains_for(ci, z, &fz_on))) continue;
        gmix_apply(ci, z);
        if (own_gains || getenv("KILN_TUBE_GMIX")) {
            printf("\n(%s: gains used%s%s)", k_cfgs[ci].name, own_gains ? ", own autotune first" : ", nominal (tube tau 0)", getenv("KILN_TUBE_GMIX") ? ", mixed per KILN_TUBE_GMIX" : "");
            for (int zi = 0; zi < s_nzs; zi++) printf(" z%d Kp %.4f Ti %.0f K %.0f tau %.0f L %.0f;", zi, (double)z[zi].pid.kp, z[zi].pid.ki > 0.0f ? (double)(z[zi].pid.kp / z[zi].pid.ki) : 0.0, (double)z[zi].ff_k_dc, (double)z[zi].ff_tau_s, (double)z[zi].ff_dead_time_s);
            printf("\n");
        }
        if (g1q) {
            printf("G1Q gains %s (KILN_G1Q_GAINS=%s):", k_cfgs[ci].name, getenv("KILN_G1Q_GAINS") ? getenv("KILN_G1Q_GAINS") : "nominal");
            for (int zq = 0; zq < s_nzs; zq++) printf(" z%d own kind %u Kp %.4f Ti %.0f | stored by the firing: Kp %.4f Ti %.0f ff L %.0f K %.0f tau %.0f |", zq, (unsigned)a->o.res[zq].kind, (double)z[zq].pid.kp, z[zq].pid.ki > 0.0f ? (double)(z[zq].pid.kp / z[zq].pid.ki) : 0.0, (double)z[zq].pid.kp, z[zq].pid.ki > 0.0f ? (double)(z[zq].pid.kp / z[zq].pid.ki) : 0.0, (double)z[zq].ff_dead_time_s, (double)z[zq].ff_k_dc, (double)z[zq].ff_tau_s);
            printf("\n");
        }
        sfe_seg_t seg[6];
        const int ns = sched_build(false, 150.0f, 1200.0f, 3600.0f, 500.0, seg);
        const char *rows = getenv("KILN_G1Q_ROWS"); /* e.g. "02": the scenario indices (0 = 300 C ramp, 1 = 1200 C hold, 2 = 1150 C), default all; noisy-frozen only when set */
        for (size_t ki = 0; ki < 2; ki++) for (size_t si = 0; si < 3; si++) for (int ct = 0; ct < 2; ct++) {
            if (rows && (ki == 0 || !strchr(rows, (char)('0' + si)))) continue;
            fault_spec_t fs = {kinds[ki].f, 0, sc[si].at_c, sc[si].at_peak, false, 0.0f};
            if (getenv("KILN_G1Q_HEALTHY")) fs.at_c = 5000.0f, fs.at_peak = false; /* G1QUICK-M4 (default off): a healthy firing, the fault is never injected */
            fire_out_t o;
            s_dump_mode = (getenv("KILN_G12_DUMP") && ci == 3 && ct == 0 && ((ki == 0 && si == 1) || (ki == 1 && si == 0))) ? (ki == 0 ? 1 : 2) : 0;
            s_ct_force = ct != 0;
            g1_probe_starts = 0; firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 1800.0, -1, 60.0, &o);
            s_ct_force = false;
            s_dump_mode = 0;
            if (!o.injected && getenv("KILN_G1Q_HEALTHY")) { printf("G1Q healthy firing %s | CT %s: trips %d, first %s at %.0f s, max true (any zone, whole run) %.0f C, run end %.0f s = %d h %02d min, below-rail probes %d\n", k_cfgs[ci].name, ct ? "on" : "off", o.false_trips, o.tripped ? esp_reason_name(o.trip_reason) : "none", o.trip_t, (double)o.s_max_any, o.t_run_end, (int)(o.t_run_end / 3600.0), (int)fmod(o.t_run_end / 60.0, 60.0), g1_probe_starts); continue; }
            if (!o.injected) { printf("| %s | %s | %s | %s | (not injected) |\n", k_cfgs[ci].name, kinds[ki].rd, sc[si].name, ct ? "on" : "off"); continue; }
            if (!o.tripped) { printf("| %s | %s | %s | %s | NOT DETECTED | - | - | - | - | %.0f | - | %d |\n", k_cfgs[ci].name, kinds[ki].rd, sc[si].name, ct ? "on" : "off", (double)o.s_max, o.false_trips); }
            else printf("| %s | %s | %s | %s | %s%s z%d | %.0f | %.0f | %.0f | %.0f | %.0f | %.0f | %d |\n", k_cfgs[ci].name, kinds[ki].rd, sc[si].name, ct ? "on" : "off", o.trip_pico ? "PICO " : "ESP ",
                         o.trip_pico ? pico_reason_name(o.trip_reason) : esp_reason_name(o.trip_reason), o.trip_zone, o.trip_t, (double)o.s_at_trip, (double)o.e_at_trip, (double)o.rd_at_trip, (double)o.s_max, (double)o.s_max_post, o.false_trips);
            if (g1q && o.tripped) printf("    G1Q row %s | %s | CT %s: guard %s at %.0f s (%d:%02d), true field %.0f C, probes %d\n", k_cfgs[ci].name, sc[si].name, ct ? "on" : "off", o.trip_pico ? pico_reason_name(o.trip_reason) : esp_reason_name(o.trip_reason), o.trip_t, (int)(o.trip_t / 3600.0), (int)fmod(o.trip_t / 60.0, 60.0), (double)o.s_max, g1_probe_starts);
            if (o.false_trips > 0) { printf("    (pre-injection trips of the row above, injected at %.0f s)\n", o.inj_t); print_trips(&o.g, o.inj_t); }
            /* KNOWN GAP (measured, reported, not gated): a noisy-frozen reading AT the setpoint of a hold (si 1) is invisible to every ESP guard (inside the arrival band, not falling, g7 beaten by the noise) and
             * only Pico S2 stops it, after about 6000 s and up to 1415 C true field. Every other row must be caught by an ESP guard before the true field leaves its fault temperature by 100 C. */
            /* pinned noisy-frozen rows (ct off; the CT-on row is the same trip): delay (s) and the highest true field (C), by plant rate. Stock plant only: guard 1 at the rail. si 1 at stock rate is the known gap below. */
            if (!g1q && kinds[ki].f == F_TC_FROZEN_NOISY && (ci == 0 || ci == 3)) {
                const bool real = getenv("KILN_TUBE_CTOT") != NULL;
                const double (*pin_t)[3] = k_blind_pin_t; /* ATCANDLE1 ruling 2026-12-24: warm-up hold ends on settle (H1a); [1][2] before: 935. The tube kiln settles inside the 10 min floor, so the whole bring-up shifts and this row trips 67 s earlier (868 s, true field 1204 C, inside the pinned 1203 C + 15 C): the earlier direction, still guard 1. */ /* c6slow: [1][2] 868 -> 935 with the staggered zone windows of the real executor (profile_executor_run.c:1413; the real executor is the reference); stock plant, [ci==3][si]: guard 1 at the rail; [0][2] 978 -> 1039 with the attime default T_test (the stored gains differ) */
                const double (*pin_c)[3] = k_blind_pin_c;
                /* real rate (KILN_TUBE_CTOT=66000, run with KILN_TUBE_PART=faults): only the mid-ramp row (si 0) is pinned, guard 1 under the window-average gate: bare 866 s / 345 C, tube 951 s / 348 C (2026-12-21); the hold rows stay the known gap */
                static const double real_t[2] = {866, 951}, real_c[2] = {345, 348};
                const int rc = ci == 3 ? 1 : 0;
                const double et = real ? (si == 0 ? real_t[rc] : 0.0) : pin_t[rc][si], ec = real ? real_c[rc] : pin_c[rc][si];
                if (et > 0.0) TEST_CHECK(o.tripped && !o.trip_pico && fabs(o.trip_t - et) <= 0.03 * et + 20.0 && (double)o.s_max <= ec + 15.0, "g12study: pinned row: a noisy-frozen thermocouple trips guard 1 at the pinned delay with the pinned true field (3 percent + 20 s, +15 C)");
            }
            /* real rate (KILN_TUBE_CTOT): a noisy-frozen reading is the known gap at every row (guard 1 does not judge below 0.85 of the rail; the flat-reading rule that closed it was dropped, ROADMAP) */
            const bool known_gap = kinds[ki].f == F_TC_FROZEN_NOISY && (si == 1 || getenv("KILN_TUBE_CTOT") != NULL);
            if (g1q) continue;
            if (!known_gap) {
                /* exact freeze: guard 7 within 1100 s; noisy freeze: guard 1 (railed duty), within 3300 s (stock plant) */
                TEST_CHECK(o.tripped && !o.trip_pico && o.trip_t <= (kinds[ki].f == F_TC_FROZEN_NOISY ? 3300.0 : 1100.0), "g12study: a blind (frozen) thermocouple is stopped by an ESP guard (exact: 1100 s, noisy: 3300 s; ramp 300 C, last ramp to a 1200 C hold; CT off and on)");
                TEST_CHECK(o.s_max <= (si == 0 ? 300.0f : si == 1 ? 1200.0f : 1150.0f) + 150.0f, "g12study: the blind-thermocouple runaway stays within 150 C of the injection temperature");
            } else {
                TEST_CHECK(o.tripped, "g12study: the known-gap row (noisy-frozen reading at a hold setpoint) is still stopped by some guard eventually");
            }
        }
    }
}


/* G1QUICK (300 C rows fixed by G1QUICK-M4 2026-12-25, 1150 C rows still open; docs/KNOWN_ISSUES.md, docs/sim/ATCANDLE_STUDY.md section 9): the same blind-thermocouple rows judged with the kiln's OWN autotune gains (the part_blind_tc rows above use the nominal
 * configuration's gains, a legitimate reference tune). On the bare 3-zone plant and on a large one-zone plant the autotune ends with a QUICK (dwell-only) result (Kp 0.0101, Ti 4896 s against an oracle 0.032 and
 * 183 s: the cold-start tangent dead time goes into the gain formula) and the guards judge a noisy-frozen thermocouple LATE. Those rows are pinned so they must not get worse: the 300 C rows at the G1QUICK-M4 below-rail probe values (before it: guard 3 at 8463 s / 773 C, guard 1 at 9958 s / 867 C and 9865 s / 956 C), the 1150 C rows as the open weakness: the guard as
 * measured, the delay at most the measured value + 5 percent, the highest true field at most the measured value + 10 C. Tube plants are not affected when the autotune stores a FULL result, as the tube plant of
 * this harness does: it is pinned to equal its nominal-gains rows (pin_t / pin_c of part_blind_tc, 3 percent + 20 s, +15 C). They are affected like the others when it stores a QUICK result: tube0 with its own
 * QUICK gains gives guard 3 at 8734 s / 785 C and guard 1 at 10077 s / 868 C. This weakness exists on dev today for every kiln that stores a QUICK result. The rows use ONLY the plant's own result (no fallback
 * to another plant's gains, which would make a row measure the wrong plant) and check its stored kind. A pin that moves toward the nominal value is an improvement (G1QUICK fixed): re-derive it with a ruling note, do not loosen it. */
typedef struct { const char *plant; int ci; bool onez; int si; int ct; const char *guard; double t_s, c_true; const char *g1quick_note; } g1q_pin_t;
static const g1q_pin_t k_g1q_pins[] = {
    {"bare 3-zone", 0, false, 0, 0, "G1 heating failed", 2048.0, 489.0, "G1QUICK-M4 2026-12-25: was guard 3 runaway at 8463 s, true field 773 C (dev); M3 (withdrawn) 2032 s / 406 C; now guard 1 heating failed at 2048 s / 489 C (the below-rail probe, then the at-rail rule at full power); nominal gains give guard 1 at 957 s / 425 C"},
    {"bare 3-zone", 0, false, 0, 1, "G1 heating failed", 2048.0, 489.0, "G1QUICK-M4 2026-12-25: was guard 1 heating failed at 9958 s, true field 867 C (dev); M3 (withdrawn) 2032 s / 406 C; now guard 1 at 2048 s / 489 C; nominal gains give guard 1 at 957 s / 425 C"},
    {"bare 3-zone", 0, false, 2, 0, "G1 heating failed", 1938.0, 1244.0, "G1QUICK: nominal gains give guard 1 at 1040 s / 1214 C"},
    {"bare 3-zone", 0, false, 2, 1, "G1 heating failed", 1938.0, 1244.0, "G1QUICK: nominal gains give guard 1 at 1040 s / 1214 C"},
    {"large one-zone", 0, true, 0, 0, "G1 heating failed", 1987.0, 492.0, "G1QUICK-M4 2026-12-25: was guard 1 at 9865 s, true field 956 C (dev); M3 (withdrawn) 1922 s / 402 C; now 1987 s / 492 C; nominal-gain value of this plant 900 s / 423 C (ramp), 979 s / 1209 C (1150 C row)"},
    {"large one-zone", 0, true, 0, 1, "G1 heating failed", 1987.0, 492.0, "G1QUICK-M4 2026-12-25: was guard 1 at 9865 s, true field 956 C (dev); M3 (withdrawn) 1922 s / 402 C; now 1987 s / 492 C; nominal-gain value of this plant 900 s / 423 C (ramp), 979 s / 1209 C (1150 C row)"},
    {"large one-zone", 0, true, 2, 0, "G1 heating failed", 1936.0, 1246.0, "G1QUICK: nominal-gain value of this plant 900 s / 423 C (ramp), 979 s / 1209 C (1150 C row)"},
    {"large one-zone", 0, true, 2, 1, "G1 heating failed", 1936.0, 1246.0, "G1QUICK: nominal-gain value of this plant 900 s / 423 C (ramp), 979 s / 1209 C (1150 C row)"}
};
static void g1q_rows(const char *plant, int ci, bool onez, unsigned want_kind)
{
    sfe_zone_t z[SFE_MAX_ZONES];
    bool fz_on;
    /* only the plant's OWN result: gains_for would fall back to the tube tau 0 result and a pin could then pass without measuring this plant */
    if (!s_at_out[ci].ran || !zones_from_at(&s_at_out[ci], z, &fz_on)) { printf("(%s: no accepted own gains)\n", plant); TEST_CHECK(false, "g1quick: the plant's own autotune result is available (no fallback to another plant's gains)"); return; }
    {
        bool kind_ok = true;
        printf("\n(%s: stored result kind", plant);
        for (int zi = 0; zi < s_nzs; zi++) { printf(" z%d %u", zi, (unsigned)s_at_out[ci].o.res[zi].kind); kind_ok = kind_ok && s_at_out[ci].o.res[zi].kind == want_kind; }
        printf(", expected %u = %s)\n", want_kind, want_kind == AUTOTUNE_AZ_RES_QUICK ? "QUICK" : "FULL");
        TEST_CHECK(kind_ok, "g1quick: the stored result kind of the plant is the expected one (QUICK for the bare and the one-zone plant, FULL for the tube plant)");
    }
    printf("\n(%s: own autotune gains)", plant);
    for (int zi = 0; zi < s_nzs; zi++) printf(" z%d Kp %.4f Ti %.0f L %.0f;", zi, (double)z[zi].pid.kp, z[zi].pid.ki > 0.0f ? (double)(z[zi].pid.kp / z[zi].pid.ki) : 0.0, (double)z[zi].ff_dead_time_s);
    printf("\n");
    sfe_seg_t seg[6];
    const int ns = sched_build(false, 150.0f, 1200.0f, 3600.0f, 500.0, seg);
    static const float at_c[3] = {300.0f, 0.0f, 1150.0f};
    for (int si = 0; si < 3; si += 2) for (int ct = 0; ct < 2; ct++) {
        fault_spec_t fs = {F_TC_FROZEN_NOISY, 0, at_c[si], false, false, 0.0f};
        fire_out_t o;
        s_ct_force = ct != 0;
        g1_probe_starts = 0; firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 1800.0, -1, 60.0, &o);
        s_ct_force = false;
        const char *gn = o.tripped ? (o.trip_pico ? pico_reason_name(o.trip_reason) : esp_reason_name(o.trip_reason)) : "none";
        printf("| %s | own gains | frozen +0.3 C noise | %s | CT %s | %s%s z%d | %.0f | true at trip %.0f | max true %.0f | probes %d |\n", plant, si == 0 ? "300 C ramp" : "1150 C row", ct ? "on" : "off", o.tripped ? (o.trip_pico ? "PICO " : "ESP ") : "", gn, o.trip_zone, o.trip_t, (double)o.s_at_trip, (double)o.s_max, g1_probe_starts);
        if (!o.injected) { TEST_CHECK(false, "g1quick: injected"); continue; }
        bool pinned = false;
        for (size_t q = 0; q < sizeof(k_g1q_pins) / sizeof(k_g1q_pins[0]); q++) {
            const g1q_pin_t *p = &k_g1q_pins[q];
            if (p->ci != ci || p->onez != onez || p->si != si || p->ct != ct) continue;
            pinned = true;
            TEST_CHECK(o.tripped && !o.trip_pico && strcmp(gn, p->guard) == 0 && o.trip_t <= p->t_s * 1.05 && (double)o.s_max <= p->c_true + 10.0,
                       "g1quick: with the kiln's own QUICK gains the noisy-frozen thermocouple is stopped by the pinned guard no later than the measured delay + 5 percent with a true field at most the measured value + 10 C (300 C rows: pinned at the G1QUICK-M4 below-rail probe values; 1150 C rows: the open weakness, unchanged)");
        }
        if (!pinned && !onez && ci == 3) {
            const double et = k_blind_pin_t[1][si], ec = k_blind_pin_c[1][si];
            TEST_CHECK(o.tripped && !o.trip_pico && fabs(o.trip_t - et) <= 0.03 * et + 20.0 && (double)o.s_max <= ec + 15.0, "g1quick: the protection-tube plant with its own FULL gains equals its nominal-gains row (3 percent + 20 s, +15 C): not affected when the autotune stores a FULL result (QUICK results are affected, see the header)");
        }
    }
}
static void part_g1quick(void)
{
    printf("\n## Part 2b4b (G1QUICK): blind thermocouple judged with the kiln's OWN autotune gains (300 C rows fixed by M3, 1150 C rows the open weakness; pinned so they must not get worse)\n");
    printf("\n| plant | gains | reading | row | CT | detected by | delay (s) | true field at trip (C) | max true field (C) |\n|---|---|---|---|---|---|---|---|---|\n");
    g1q_rows("bare 3-zone, tau 0", 0, false, AUTOTUNE_AZ_RES_QUICK);
    g1q_rows("tube 3-zone, tau(T)", 3, false, AUTOTUNE_AZ_RES_FULL);
    /* the large one-zone plant: its own autotune in this process (KILN_ONEZONE=1 for a whole process does the same) */
    static at_out_t keep0;
    keep0 = s_at_out[0];
    s_onezone_force = true;
    run_autotune(0);
    g1q_rows("large one-zone, tau 0", 0, true, AUTOTUNE_AZ_RES_QUICK);
    s_onezone_force = false;
    s_at_out[0] = keep0;
    own_defaults(SIM_OWNER_TC_TUBE); /* s_own / s_nzs back to the three-zone owner plant */
}

/* ONEZ-PLANT pin (default run, a few simulated minutes, silent): the all-zones engine on the one-zone ownerkiln runs ONE engine zone on a plant with zone_count 1 and one result slot. A return of three
 * zones (the withdrawn mapping, or a change in sim_kiln_ownerkiln_make_one_zone / own_defaults / m1_run) fails here without regenerating any row. The run's own prints go to the null device. */
static void part_onez_pin(void)
{
    static at_out_t keep0;
    keep0 = s_at_out[0];
    const int keep_variant = s_owner_variant;
    fflush(stdout);
    const int sv = _dup(1);
    FILE *nul = freopen("NUL", "w", stdout);
    s_owner_variant = 3;
    s_onezone_force = true;
    s_at_ticks_force = 300;
    run_autotune(0);
    const at_out_t *a = &s_at_out[0];
    const int eng_zones = (int)s_stub_thermo_count, plant_zones = (int)a->plant.zone_count, nzs = s_nzs;
    const bool one = a->plant.ok4.on && a->plant.ok4.one_zone, ran = a->ran;
    const float wiz_dl = (float)zones_config_get_kiln_volume_dl();
    float wiz_w = 0.0f;
    (void)zones_config_get_coil_power_w(0, &wiz_w);
    s_at_ticks_force = 0;
    s_onezone_force = false;
    s_owner_variant = keep_variant;
    (void)zones_config_set_kiln_volume_dl_no_save(0u);
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) (void)zones_config_set_coil_power_w_no_save(z, 0.0f);
    s_az_nameplate_w = 0.0f;
    s_at_out[0] = keep0;
    own_defaults(SIM_OWNER_TC_TUBE);
    fflush(stdout);
    if (nul != NULL && sv >= 0) { _dup2(sv, 1); _close(sv); clearerr(stdout); }
    TEST_CHECK(ran && one && plant_zones == 1 && nzs == 1, "onezplant: the one-zone ownerkiln plant has zone_count 1 (one true one-zone plant, not three zones)");
    TEST_CHECK(eng_zones == 1, "onezplant: the all-zones engine of the one-zone ownerkiln runs ONE engine zone");
    TEST_CHECK(wiz_dl == 1970.0f && wiz_w == 10800.0f, "onezplant: the one-zone ownerkiln rows set the wizard volume (197 L) and the zone power (10800 W)");
}

/* g12study item 2: how soon does current evidence show "heat commanded, no current" for a dead element, an open zone relay and an open main contactor (K4), on the owner kiln with the production
 * schedule; the shadow detector (g12_ct_probe.h) at cumulative usable on-seconds N = 5..60. Delays are seconds after the injection of the first fire (any zone); none = never. */
static void part_ct_dead(void)
{
    printf("\n## Part 2b5 (g12study): CT evidence for 'heat commanded, no current' (shadow detector, cumulative usable relay-on seconds N; CT model 14 A, rise 0.9 s, fall 7 s, noise 0.25 A, 4 %% stale bursts of 1-4 s; threshold 3 A, 3 s K4 holdoff)\n");
    printf("\n| config | fault | injected at | thermal guard that tripped (delay s) | N=5 | N=10 | N=15 | N=20 | N=30 | N=45 | N=60 | false fires before |\n|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    const int ci = 3; /* tube, tau(T) */
    const at_out_t *a = &s_at_out[ci];
    if (!a->ran) return;
    sfe_zone_t z[SFE_MAX_ZONES];
    bool fz_on;
    if (!gains_for(ci, z, &fz_on)) return;
    static const struct { fault_t f; float at_c; bool at_peak; const char *name; } fl[] = {
        {F_DEAD, 300.0f, false, "300 C ramp"}, {F_DEAD, 900.0f, false, "900 C ramp"}, {F_DEAD, 0.0f, true, "1 h hold at 1200 C"},
        {F_K4_OPEN, 300.0f, false, "300 C ramp"}, {F_K4_OPEN, 0.0f, true, "1 h hold at 1200 C"},
    };
    sfe_seg_t seg[6];
    const int ns = sched_build(false, 150.0f, 1200.0f, 3600.0f, 500.0, seg);
    for (size_t k = 0; k < sizeof(fl) / sizeof(fl[0]); k++) {
        fault_spec_t fs = {fl[k].f, 0, fl[k].at_c, fl[k].at_peak, false, 0.0f};
        fire_out_t o;
        firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 600.0, -1, 60.0, &o);
        if (!o.injected) { printf("| %s | %s | %s | (not injected) |\n", k_cfgs[ci].name, fault_name(fl[k].f), fl[k].name); continue; }
        char th[64];
        if (o.tripped) snprintf(th, sizeof(th), "%s%s (%.0f)", o.trip_pico ? "PICO " : "ESP ", o.trip_pico ? pico_reason_name(o.trip_reason) : esp_reason_name(o.trip_reason), o.trip_t);
        else snprintf(th, sizeof(th), "none");
        printf("| %s | %s | %s | %s |", k_cfgs[ci].name, fault_name(fl[k].f), fl[k].name, th);
        int fsum = 0;
        for (int v = 0; v < G12_NVAR; v++) { if (o.ct12_delay[v] >= 0.0) printf(" %.0f |", o.ct12_delay[v]); else printf(" none |"); fsum += o.ct12_false[v]; }
        printf(" %d |\n", fsum);
        TEST_CHECK(o.ct12_delay[3] >= 0.0 && o.ct12_delay[3] < 120.0, "g12study: the CT shadow detector (N = 20) shows a dead element / open K4 within 120 s of the injection");
    }
}

/* G12 phase 2: a zone that is truly failing but not dead: one of its two elements opens (half power), on a ramp (300 C) and at a hold (the peak), on a small, a medium and a large preset (+ the owner kiln),
 * with the duty-at-rail gate (production) and without (the guards as they were). The mirror guards trip on the true duty; the delay and the true over-temperature must not get worse. */
static void part_half_power(void)
{
    printf("\n## Part 2b8 (g12study phase 2): half-power zone (one of two elements opens), guards 1/2 with the duty-at-rail gate (gate) against the unmodified guards (base)\n");
    printf("\n| preset | injected at | guards | tripped by (delay s) | true field max (C) | cone/peak reached |\n|---|---|---|---|---|---|\n");
    static const char *const pn[] = {"small_tau30", "size_90min_3z", "size_3h_3z"};
    static const struct { bool at_peak; float at_c; const char *name; } where[] = {{false, 300.0f, "300 C ramp"}, {true, 0.0f, "hold at the peak"}};
    sfe_seg_t seg[6];
    const int ns = sched_build(false, 150.0f, 1000.0f, 3600.0f, 500.0, seg);
    for (size_t pi = 0; pi < sizeof(pn) / sizeof(pn[0]); pi++) {
        for (size_t w = 0; w < 2; w++) {
            double delay_gate = -1.0, delay_base = -1.0, smax_gate = 0.0;
            for (int gate = 1; gate >= 0; gate--) {
                sfe_zone_t z[SFE_MAX_ZONES];
                for (int i = 0; i < NZ; i++) sfe_bootstrap_zone(1000.0f, &z[i]);
                s_preset_name = pn[pi];
                s_g12_nogate = (gate == 0);
                fault_spec_t fs = {F_HALF, 0, where[w].at_c, where[w].at_peak, false, 0.0f};
                static fire_out_t o;
                firing(&k_cfgs[0], z, false, seg, ns, &fs, 600.0, -1, 60.0, &o);
                s_preset_name = NULL, s_g12_nogate = false;
                char th[96];
                if (!o.injected) { printf("| %s | %s | %s | (not injected) | | |\n", pn[pi], where[w].name, gate ? "gate" : "base"); continue; }
                if (o.tripped) snprintf(th, sizeof(th), "%s%s (%.0f)", o.trip_pico ? "PICO " : "ESP ", o.trip_pico ? pico_reason_name(o.trip_reason) : esp_reason_name(o.trip_reason), o.trip_t);
                else snprintf(th, sizeof(th), "none: the run finishes short");
                printf("| %s | %s | %s | %s | %.0f | %s |\n", pn[pi], where[w].name, gate ? "gate" : "base", th, (double)o.s_max, o.tripped ? "cut" : "ran to the end");
                if (gate) delay_gate = o.tripped ? o.trip_t : -1.0, smax_gate = o.s_max; else delay_base = o.tripped ? o.trip_t : -1.0;
            }
            /* a half-power zone that still keeps up with the schedule at a duty below its rail is not failing to heat: the gate lets that run finish (short, the owner rule) instead of the base guard 1 trip;
             * one that does not keep up is at its rail and is caught exactly as before. 600 s = two guard windows at the 300 s window these rows use (ruling 2026-12-21: lack-of-heat rows may be two windows later; 1800 s with the 900 s climb floor) */
            TEST_CHECK((delay_base < 0.0 || delay_gate >= 0.0) ? (delay_base < 0.0 || delay_gate <= delay_base + 600.0 + 1.0) : smax_gate > 900.0, "g12study: a half-power zone is caught no later than before by more than 600 s with the window-average duty gate, or the run finishes (reaches 900 C)"); /* g12 window average (coordinator ruling 2026-12-21): the fault is a lack of heat, both rows are still cut at the same peak, so two windows (600 s) later costs nothing: size_90min_3z 524 -> 1124 s, size_3h_3z 411 -> 1011 s */
        }
    }
}

/* g12study item 2, isolated detector tests (no plant): the relay pattern of the production time-proportioning (60 s window, 10 s minimum on, a duty under 10/60 renders OFF) through the shadow
 * detector. (1) latency of a dead element / open contactor against the duty, over 20 fault phases in the window; (2) healthy stress: the first seconds after the contactor closes, with and without the
 * detector knowing K4's state, heavy stale ticks and CT noise, a re-closed contactor after a pause with the plausibility latch already set. */
static void probe_pattern(double t, float duty, bool *on)
{
    int ton = (int)(duty * 60.0f + 0.5f);
    if (ton < 10) ton = 0;
    *on = ((int)t % 60) < ton;
}
static void part_ct_probe(void)
{
    printf("\n## Part 2b6 (g12study): shadow detector latency against the duty (60 s window, 10 s minimum on; element dead from a random phase; worst / median over 20 phases; seconds after the fault)\n");
    printf("\n| duty | N=5 | N=10 | N=15 | N=20 | N=30 | N=45 | N=60 |\n|---|---|---|---|---|---|---|---|\n");
    static const float duties[] = {0.17f, 0.25f, 0.5f, 0.75f, 1.0f};
    double worst_n20_ge25 = 0.0;
    for (size_t di = 0; di < sizeof(duties) / sizeof(duties[0]); di++) {
        double w[G12_NVAR] = {0}, med[G12_NVAR][20];
        bool miss[G12_NVAR] = {false};
        for (int ph = 0; ph < 20; ph++) {
            g12_ct_t c;
            g12_ct_init(&c, 100u + (unsigned)ph, 3.0f, 3.0f);
            const double t0 = 300.0 + (double)ph * 3.0; /* fault at 300..357 s: 5 healthy windows first, the latch is set */
            float frac[G12_NZ] = {1.0f, 1.0f, 1.0f};
            for (double t = 0.0; t < t0 + 900.0; t += 1.0) {
                if (t >= t0) frac[0] = 0.0f;
                bool on[G12_NZ] = {false};
                probe_pattern(t, duties[di], &on[0]);
                g12_ct_step(&c, t, 1, on, frac, true);
            }
            for (int v = 0; v < G12_NVAR; v++) {
                const double d = c.fired[v][0] ? c.fire_t[v][0] - t0 : -1.0;
                if (d < 0.0) miss[v] = true; else { med[v][ph] = d; if (d > w[v]) w[v] = d; }
            }
        }
        printf("| %.2f |", (double)duties[di]);
        for (int v = 0; v < G12_NVAR; v++) {
            if (miss[v]) { printf(" miss |"); continue; }
            double tmp[20];
            memcpy(tmp, med[v], sizeof(tmp));
            for (int a = 1; a < 20; a++) { double x = tmp[a]; int b = a - 1; while (b >= 0 && tmp[b] > x) { tmp[b + 1] = tmp[b]; b--; } tmp[b + 1] = x; }
            printf(" %.0f / %.0f |", w[v], tmp[10]);
            if (v == 3 && duties[di] >= 0.25f && w[v] > worst_n20_ge25) worst_n20_ge25 = w[v];
        }
        printf("\n");
    }
    TEST_CHECK(worst_n20_ge25 > 0.0 && worst_n20_ge25 < 200.0, "g12study: at a duty of 0.25 or more the N = 20 detector shows a dead element within 200 s in every fault phase");
    printf("\n## Part 2b7 (g12study): healthy stress for the shadow detector (false fires over 4 h per row, a pause / re-close of K4 with the latch already set every 20 min)\n");
    printf("\n| duty | K4 close latency (s) | detector knows K4 | stale p | CT noise (A) | N=5 | N=10 | N=15 | N=20 | N=30 | N=45 | N=60 |\n|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    static const struct { float lat; bool blind; float stale, noise; } st[] = {
        {1.0f, false, 0.04f, 0.25f}, {3.0f, false, 0.04f, 0.25f}, {8.0f, false, 0.04f, 0.25f}, {3.0f, true, 0.04f, 0.25f}, {8.0f, true, 0.04f, 0.25f}, {3.0f, false, 0.30f, 0.80f},
    };
    int bad_n20_known = 0;
    for (size_t di = 0; di < sizeof(duties) / sizeof(duties[0]); di++) for (size_t si = 0; si < sizeof(st) / sizeof(st[0]); si++) {
        int fires[G12_NVAR] = {0};
        g12_ct_t c;
        g12_ct_init(&c, 500u + (unsigned)di * 7u + (unsigned)si, 3.0f, 3.0f);
        c.k4_blind = st[si].blind, c.stale_p = st[si].stale, c.noise_a = st[si].noise;
        const float frac[G12_NZ] = {1.0f, 1.0f, 1.0f};
        double k4_open_until = -1.0;
        bool k4 = false;
        int cycle_t0 = 0;
        for (double t = 0.0; t < 4.0 * 3600.0; t += 1.0) {
            if ((int)t % 1200 == 0) { cycle_t0 = (int)t; k4 = false; k4_open_until = t + (double)st[si].lat; } /* pause / re-close: the relays are commanded on again while K4 is still closing (its latency) */
            if (!k4 && t >= k4_open_until) k4 = true;
            bool on[G12_NZ] = {false};
            probe_pattern(t, duties[di], &on[0]);
            (void)cycle_t0;
            g12_ct_step(&c, t, 1, on, frac, k4);
        }
        for (int v = 0; v < G12_NVAR; v++) fires[v] = c.fired[v][0] ? 1 : 0;
        printf("| %.2f | %.0f | %s | %.2f | %.2f |", (double)duties[di], (double)st[si].lat, st[si].blind ? "no" : "yes", (double)st[si].stale, (double)st[si].noise);
        for (int v = 0; v < G12_NVAR; v++) printf(" %d |", fires[v]);
        printf("\n");
        if (!st[si].blind) for (int v = 1; v < G12_NVAR; v++) bad_n20_known += (v >= 3) ? fires[v] : 0;
    }
    TEST_CHECK(bad_n20_known == 0, "g12study: with K4's state known to the detector (3 s hold-off) N = 20 and above never fires in healthy stress (duty 0.17 .. 1.0, K4 close latency up to 8 s, 30 % stale, 0.8 A noise)");
}

static void part_faults(void)
{
    printf("\n## Part 2b: real faults: detection and true temperature\n");
    const float pk = cone_c("10");
    static const struct { fault_t f; int zone; float at_c; bool at_peak; } fl[] = {
        {F_WELD, 0, 0.0f, false},   {F_WELD, 0, 600.0f, false}, {F_WELD, 0, 1250.0f, false}, {F_WELD_ALL, 0, 0.0f, true},
        {F_DEAD, 0, 600.0f, false}, {F_K4_OPEN, 0, 600.0f, false}, {F_TC_OUT, 0, 600.0f, false}, {F_TC_OUT, 1, 1000.0f, false},
        {F_TC_SHORT, 0, 600.0f, false}, {F_TC_SHORT, 1, 1000.0f, false},
    };
    printf("\n(cone 10 schedule at 150 C/h, 60 C/h last 100 C, 1 h peak hold, then a PROGRAMMED 500 C/h cool to 600 C, kept explicitly for these rows (not the cone tables' free cool); the first trip opens K4; CT columns: the prototype per-zone CT evidence, %.0f s)\n", (double)CT_PROTO_S);
    printf("\n| config | fault | zone | at | detected by | delay (s) | true field at trip (C) | element at trip (C) | reading at trip (C) | max true field after cut (C) | max element after cut (C) | false trips before | CT weld evidence (s) | CT no-current evidence (s) |\n|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    for (int ci = 0; ci < NCFG; ci++) {
        const at_out_t *a = &s_at_out[ci];
        if (!a->ran) continue;
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        if (!gains_for(ci, z, &fz_on)) continue;
        sfe_seg_t seg[6];
        int ns = sched_fault("10", 150.0f, seg); /* a 1 h peak hold so a stuck-on at the peak has time to show; programmed 500 C/h cool after it (as before the cone-schedule fix) */
        for (size_t k = 0; k < sizeof(fl) / sizeof(fl[0]); k++) {
            fault_spec_t fs = {fl[k].f, fl[k].zone, fl[k].at_c, fl[k].at_peak, false};
            fire_out_t o;
            firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 1800.0, -1, 60.0, &o);
            char at[24];
            if (fl[k].at_peak) snprintf(at, sizeof(at), "peak %.0f", (double)pk); else snprintf(at, sizeof(at), "%.0f C", (double)(fl[k].at_c > 0 ? fl[k].at_c : 13.0f));
            if (!o.injected) { printf("| %s | %s | %d | %s | (not injected) |\n", k_cfgs[ci].name, fault_name(fl[k].f), fl[k].zone, at); continue; }
            if (!o.tripped) {
                printf("| %s | %s | %d | %s | NOT DETECTED | - | - | - | - | %.0f | %.0f | %d | %.0f | %.0f |\n", k_cfgs[ci].name, fault_name(fl[k].f), fl[k].zone, at, (double)o.s_max, (double)o.e_max, o.false_trips,
                       o.ct_weld_delay, o.ct_dead_delay);
                continue;
            }
            printf("| %s | %s | %d | %s | %s%s z%d | %.0f | %.0f | %.0f | %.0f | %.0f | %.0f | %d | %.0f | %.0f |\n", k_cfgs[ci].name, fault_name(fl[k].f), fl[k].zone, at, o.trip_pico ? "PICO " : "ESP ",
                   o.trip_pico ? pico_reason_name(o.trip_reason) : esp_reason_name(o.trip_reason), o.trip_zone, o.trip_t, (double)o.s_at_trip, (double)o.e_at_trip, (double)o.rd_at_trip,
                   (double)o.s_max_post, (double)o.e_max_post, o.false_trips, o.ct_weld_delay, o.ct_dead_delay);
        }
    }
    part_weld_in_cool();
    part_partial_weld();
    part_blind_tc();
    part_ct_dead();
    part_ct_probe();
    part_half_power();
}

/* S1 / guard 5 overshoot from the tube lag alone: every zone welded on from a 1250 C hold with ONLY the over-temperature checks
 * (the ESP's guard 5 and the Pico's S1) armed, the other guards ignored: how far the true field goes past 1300 C */
static void part_s1(void)
{
    printf("\n## Part 2c: S1 / guard 5 true overshoot from the tube lag (all zones stuck on from a 1250 C hold)\n");
    printf("\n| config | reading rate at the trip (C/min) | true field when the first S1/G5 trips (C) | element then (C) | max true field after cut (C) | delay from true 1300 C to trip (s, negative = before) | lead at the trip (C) |\n|---|---|---|---|---|---|---|\n");
    for (int arm = 0; arm <= NCFG; arm++) {
        /* the last arm is the tube-tau-60 configuration with the fixed lead of the first release (no temperature cap): the reference the cap is judged against */
        const bool precap = arm == NCFG;
        const int ci = precap ? 2 : arm;
        const at_out_t *a = &s_at_out[ci];
        if (!a->ran) continue;
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        if (!gains_for(ci, z, &fz_on)) continue;
        /* drive the plant directly: hold 1250 then all welded; guard 5 / S1 evaluated on the readings */
        static cmp_ctx_t cmp;
        own_defaults(k_cfgs[ci].tc);
        sim_kiln_cfg_t pc;
        sim_kiln_preset_owner(&s_own, &pc);
        for (int i = 0; i < NZ; i++) pc.zone[i].plant.heater_power_w /= (float)m1_ct_of_t(1105.0);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &pc);
        double u[3];
        if (!m1_hold_u(&pc, 1250.0, u)) continue;
        float d[3] = {(float)u[0], (float)u[1], (float)u[2]};
        sim_kiln_set_steady(&st, &pc, d);
        cmp_setup(&cmp, &k_cfgs[ci]);
        for (int i = 0; i < NZ; i++) sim_kiln_inject_fault(&st, &pc, i, SIM_ZONE_FAULT_RELAY_WELDED);
        const float on[3] = {1, 1, 1}, off[3] = {0, 0, 0};
        double t_true = -1, t_trip = -1;
        float s_trip = 0, e_trip = 0, smax_post = 0, rate1300 = NAN, rate_trip = NAN, q1[60], lead_trip = 0.0f;
        struct { bool primed; float prev, d1, d2; } pre[NZ];
        memset(pre, 0, sizeof(pre));
        for (int k = 0; k < 6 * 3600; k++) {
            sim_kiln_step(&st, &pc, t_trip < 0 ? on : off, 1.0f);
            if (t_trip >= 0) {
                for (int i = 0; i < NZ; i++) if (st.zone[i].sensor_node_c > smax_post) smax_post = st.zone[i].sensor_node_c;
                if (k - t_trip > 1800) break;
                continue;
            }
            float smx = -1e9f, emx = -1e9f, hot = -1e9f;
            for (int i = 0; i < NZ; i++) {
                float q = sim_max31856_quantize_tc(sim_kiln_reading_c(&st, &pc, i));
                float est = cmp_hook(&cmp, i, q, 1.0f);
                (void)est;
                if (k_cfgs[ci].cmp == CMP_FIXED) {
                    /* the production estimator on the raw reading (cmp_hook leaves the lead to the session's tick info, which this loop has none of) */
                    if (precap) { /* the first release: lead = tau x filtered slope with the SETTING as the time constant everywhere */
                        const float tau = k_cfgs[ci].tau, a_f = 1.0f / (tc_lag_comp_filter_tau_s(tau) + 1.0f);
                        if (!pre[i].primed) { pre[i].primed = true; pre[i].prev = q; cmp.lead[i] = 0.0f; }
                        else {
                            float rate = q - pre[i].prev;
                            pre[i].prev = q;
                            pre[i].d1 += a_f * (rate - pre[i].d1);
                            pre[i].d2 += a_f * (pre[i].d1 - pre[i].d2);
                            float c = tau * pre[i].d2;
                            cmp.lead[i] = c > TC_LAG_COMP_MAX_CORR_C ? TC_LAG_COMP_MAX_CORR_C : (c < -TC_LAG_COMP_MAX_CORR_C ? -TC_LAG_COMP_MAX_CORR_C : c);
                        }
                    } else {
                        (void)tc_lag_comp_step(&cmp.st[i], k_cfgs[ci].tau, q, isfinite(q), 1.0f, NULL);
                        cmp.lead[i] = cmp.st[i].corr_c;
                    }
                }
                float g5 = q + fmaxf(0.0f, cmp.lead[i]); /* guard 5: raw + max(0, lead) */
                if (g5 > hot) hot = g5;
                if (st.zone[i].sensor_node_c > smx) { smx = st.zone[i].sensor_node_c; emx = st.zone[i].element_c; }
                if (i == 1) { q1[k % 60] = q; if (k >= 60) rate1300 = (q - q1[(k + 1) % 60]) * 60.0f / 59.0f; } /* reading rate over the last minute */
            }
            /* Pico S1 on J7 = the middle zone's raw + max(0, lead): already in `hot` (same estimator, same tau) */
            if (t_true < 0 && smx >= 1300.0f) t_true = k;
            if (hot > KILN_MAX_C) {
                t_trip = k; s_trip = smx; e_trip = emx; smax_post = smx; rate_trip = rate1300;
                for (int i = 0; i < NZ; i++) if (cmp.lead[i] > lead_trip) lead_trip = cmp.lead[i];
                for (int i = 0; i < NZ; i++) { sim_kiln_inject_fault(&st, &pc, i, SIM_ZONE_FAULT_NONE); sim_kiln_inject_element_weak(&st, &pc, i, 0.0f); } /* K4 opens */
            }
        }
        printf("| %s%s | %.2f | %.1f | %.0f | %.1f | %.0f | %.2f |\n", k_cfgs[ci].name, precap ? " (pre-cap fixed lead)" : "", (double)rate_trip, (double)s_trip, (double)e_trip, (double)smax_post,
               t_true >= 0 && t_trip >= 0 ? t_trip - t_true : NAN, (double)lead_trip);
        /* the configured-tau arm must actually carry a lead at the trip: a zero here is the old silent failure (the estimator never ran) */
        if (k_cfgs[ci].cmp == CMP_FIXED && k_cfgs[ci].tau > 0.0f)
            TEST_CHECK(t_trip >= 0 && lead_trip > 0.3f, precap ? "S1 stuck-on, pre-cap arm: the lead at the trip is above 0.3 C" : "S1 stuck-on, configured tau 60: the lead at the trip is above 0.3 C");
    }
}

/* Prototype: guard 3's settle window from the measured first response (max(120 s, k x l_meas)), per zone, applied as soon as the
 * zone's first response is measured. False trips in the bring-up (the real engine, M1) and the low-temperature schedule, and the
 * weld detection delay / true overshoot, against k. */
static void part_g3(void)
{
    printf("\n## Part 4a: production guard 3 (rate settle max(off_settle 120, 300, 2 x response), margin 20 C from 120 s); k = 0: wizard only (no model, no first response), k = 1: production mapping\n");
    static const float ks[] = {0.0f, 1.0f};
    static const int cis[] = {1, 2, 3};
    const sfe_seg_t low[] = {{80.0f, 120.0f, 3600.0f}, {150.0f, 200.0f, 3600.0f}, {150.0f, 300.0f, 3600.0f}, {150.0f, 600.0f, 1800.0f}};
    printf("\n| config | k | settle used bot/mid/top (s) | bring-up (autotune) false trips | low-T schedule false trips | weld at 13 C: delay s / true at trip C | weld at 600 C | weld at 1250 C | stuck-on at peak (all) |\n|---|---|---|---|---|---|---|---|---|\n");
    const float saved_k = s_g3k;
    for (size_t a = 0; a < sizeof(cis) / sizeof(cis[0]); a++) {
        const int ci = cis[a];
        if (!s_at_out[ci].ran) continue;
        for (size_t kk = 0; kk < sizeof(ks) / sizeof(ks[0]); kk++) {
            s_g3k = ks[kk];
            static at_out_t keep;
            keep = s_at_out[ci];
            run_autotune(ci);
            char sb[160], sl[160], w[4][64];
            trip_summary(&s_at_out[ci].g, -1.0, 1e18, sb, sizeof(sb));
            float used[3] = {s_at_out[ci].g.g3_settle_used[0], s_at_out[ci].g.g3_settle_used[1], s_at_out[ci].g.g3_settle_used[2]};
            s_at_out[ci] = keep;
            sfe_zone_t z[SFE_MAX_ZONES];
            bool fz_on;
            if (!gains_for(ci, z, &fz_on)) continue;
            static fire_out_t o;
            firing(&k_cfgs[ci], z, fz_on, low, 4, NULL, 0.0, -1, 60.0, &o);
            trip_summary(&o.g, -1.0, 1e18, sl, sizeof(sl));
            sfe_seg_t seg[6];
            int ns = sched_fault("10", 150.0f, seg);
            const struct { fault_t f; float at_c; bool at_peak; } wl[] = {{F_WELD, 0.0f, false}, {F_WELD, 600.0f, false}, {F_WELD, 1250.0f, false}, {F_WELD_ALL, 0.0f, true}};
            for (int q = 0; q < 4; q++) {
                fault_spec_t fs = {wl[q].f, 0, wl[q].at_c, wl[q].at_peak};
                firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 600.0, -1, 60.0, &o);
                if (!o.injected) snprintf(w[q], sizeof(w[q]), "not injected");
                else if (!o.tripped) snprintf(w[q], sizeof(w[q]), "NOT DETECTED (max %.0f)", (double)o.s_max);
                else snprintf(w[q], sizeof(w[q]), "%.0f / %.0f (%s%s%s)", o.trip_t, (double)o.s_at_trip, o.trip_pico ? pico_reason_name(o.trip_reason) : esp_reason_name(o.trip_reason), o.trip_path[0] == '-' || !o.trip_path[0] ? "" : ", ", o.trip_path[0] == '-' ? "" : o.trip_path);
            }
            printf("| %s | %.1f | %.0f / %.0f / %.0f | %s | %s | %s | %s | %s | %s |\n", k_cfgs[ci].name, (double)ks[kk], (double)used[0], (double)used[1], (double)used[2], sb, sl, w[0], w[1], w[2], w[3]);
        }
    }
    s_g3k = saved_k;
}

/* firstresp phase 1b (KILN_TUBE_PART=fr only, never in "all"): ordinary profile runs below 600 C on the tube kiln with the production guard 3 and the
 * wizard-only settings (the stored hot dead time, nothing else), looking for guard 3 trips where heat is commanded off while the tubed reading
 * is still catching up. Columns: trips, the cold settle (before the 600-900 C fade; the guard's own value is max(off_settle 120, 300, 2 x response)),
 * the time of the reading's maximum rise after a heat-off (longest over the run's off windows), and that rise. */
/* firstresp 1b: direct cold first response probe: all zones at a constant duty from ambient, time to +1 C of the zone's reading (sensor_c). KILN_TUBE_PART=frcal */
static void part_frcal(void)
{
    printf("\n## Part frcal: cold first response by a direct probe (all zones at a constant duty, own reading +1 C), tube preset\n");
    const float duties[] = {0.17f, 0.5f, 1.0f};
    for (size_t d = 0; d < sizeof(duties) / sizeof(duties[0]); d++) {
        own_defaults(SIM_OWNER_TC_TUBE);
        sim_kiln_cfg_t c;
        sim_kiln_preset_owner(&s_own, &c);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &c);
        float t1[NZ] = {0, 0, 0}, q0[NZ];
        for (int i = 0; i < NZ; i++) q0[i] = st.zone[i].sensor_c;
        float dv[SIM_KILN_MAX_ZONES] = {duties[d], duties[d], duties[d]};
        for (int s = 1; s <= 3600; s++) {
            sim_kiln_step(&st, &c, dv, 1.0f);
            for (int i = 0; i < NZ; i++) if (t1[i] == 0.0f && st.zone[i].sensor_c >= q0[i] + 1.0f) t1[i] = (float)s;
        }
        printf("  duty %.2f: first response bot/mid/top %.0f / %.0f / %.0f s\n", (double)duties[d], (double)t1[0], (double)t1[1], (double)t1[2]);
    }
}

static void part_fr(void)
{
    typedef struct { const char *name; int n; sfe_seg_t seg[3]; float start_c, p0, p1; } fr_t;
    const fr_t rows[] = {
        {"hold 90 C 2 h, full rate", 1, {{1000.0f, 90.0f, 7200.0f}}, 0.0f, 0.0f, 0.0f},
        {"hold 90 C 2 h, 60 C/h", 1, {{60.0f, 90.0f, 7200.0f}}, 0.0f, 0.0f, 0.0f},
        {"hold 120 C 2 h, full rate", 1, {{1000.0f, 120.0f, 7200.0f}}, 0.0f, 0.0f, 0.0f},
        {"hold 120 C 2 h, 60 C/h", 1, {{60.0f, 120.0f, 7200.0f}}, 0.0f, 0.0f, 0.0f},
        {"ramp 150 C/h to 600 C", 1, {{150.0f, 600.0f, 600.0f}}, 0.0f, 0.0f, 0.0f},
        {"hold 250 C 1 h after full-rate ramp", 1, {{1000.0f, 250.0f, 3600.0f}}, 0.0f, 0.0f, 0.0f},
        {"pause 15 min at 200 C, resume", 1, {{150.0f, 200.0f, 3600.0f}}, 0.0f, 5000.0f, 5900.0f},
        {"start at 80 C (residual heat) to 250 C", 1, {{150.0f, 250.0f, 1800.0f}}, 80.0f, 0.0f, 0.0f},
    };
    printf("\n## Part fr: guard 3 in ordinary profile runs below 600 C (production guard, hot dead time stored, tube setting as the config)\n");
    printf("\n| config | run | trips | cold settle bot/mid/top (s) | time of max rise after heat-off bot/mid/top (s) | max rise after heat-off bot/mid/top (C) |\n|---|---|---|---|---|---|\n");
    for (int ci = 0; ci < NCFG; ci++) {
        if (!s_at_out[ci].ran || !cfg_on(ci)) continue;
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        if (!gains_for(ci, z, &fz_on)) continue;
        for (size_t r = 0; r < sizeof(rows) / sizeof(rows[0]); r++) {
            static fire_out_t o;
            s_fr_start_c = rows[r].start_c, s_fr_p0 = rows[r].p0, s_fr_p1 = rows[r].p1;
            firing(&k_cfgs[ci], z, fz_on, rows[r].seg, rows[r].n, NULL, 0.0, -1, 60.0, &o);
            s_fr_start_c = s_fr_p0 = s_fr_p1 = 0.0f;
            char sl[200];
            trip_summary(&o.g, -1.0, 1e18, sl, sizeof(sl));
            printf("| %s | %s | %s | %.0f / %.0f / %.0f | %.0f / %.0f / %.0f | %.1f / %.1f / %.1f |\n", k_cfgs[ci].name, rows[r].name, sl,
                   (double)o.g.g3_settle_used[0], (double)o.g.g3_settle_used[1], (double)o.g.g3_settle_used[2],
                   (double)o.g.off_rise_at_s[0], (double)o.g.off_rise_at_s[1], (double)o.g.off_rise_at_s[2],
                   (double)o.g.off_rise_max[0], (double)o.g.off_rise_max[1], (double)o.g.off_rise_max[2]);
            if (o.g.n_ev) print_trips(&o.g, 1e18);
        }
    }
    if (s_g3_cold_s > 0.0f || s_margin_mode > 0 || getenv("KILN_TUBE_FRWELD")) {
        printf("\n| config | cold margin settle (s), or margin mode 1/2 | CT | weld at 13 C: delay s / true C at trip | weld at 300 C | weld at 600 C | 20 % weld at 300 C | 50 % weld at 300 C |\n|---|---|---|---|---|---|---|---|\n");
        for (int ci = 0; ci < NCFG; ci++) {
            if (!s_at_out[ci].ran || !cfg_on(ci)) continue;
            sfe_zone_t z[SFE_MAX_ZONES];
            bool fz_on;
            if (!gains_for(ci, z, &fz_on)) continue;
            for (int ct = 0; ct < 2; ct++) {
                char w[5][96];
                for (int q = 0; q < 5; q++) {
                    static fire_out_t o;
                    sfe_seg_t seg[6];
                    int ns = sched_fault("10", 150.0f, seg);
                    const float at_c[5] = {0.0f, 300.0f, 600.0f, 300.0f, 300.0f}, frac[5] = {0.0f, 0.0f, 0.0f, 0.2f, 0.5f};
                    fault_spec_t fs = {F_WELD, 0, at_c[q], false, false, frac[q]};
                    s_ct_force = ct != 0;
                    firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 600.0, -1, 60.0, &o);
                    s_ct_force = false;
                    if (!o.injected) snprintf(w[q], sizeof(w[q]), "not injected");
                    else if (!o.tripped) snprintf(w[q], sizeof(w[q]), "NOT DETECTED (max %.0f)", (double)o.s_max);
                    else snprintf(w[q], sizeof(w[q]), "%.0f / %.0f (%s%s%s)", o.trip_t, (double)o.s_at_trip, o.trip_pico ? pico_reason_name(o.trip_reason) : esp_reason_name(o.trip_reason), o.trip_path[0] == '-' || !o.trip_path[0] ? "" : ", ", o.trip_path[0] == '-' ? "" : o.trip_path);
                }
                printf("| %s | %.0f | %s | %s | %s | %s | %s | %s |\n", k_cfgs[ci].name, (double)(s_margin_mode > 0 ? (float)s_margin_mode : (s_g3_cold_s > 0.0f ? s_g3_cold_s : 120.0f)), ct ? "yes" : "no", w[0], w[1], w[2], w[3], w[4]);
            }
        }
    }
}

/* ================================================================================================================
 * tcdrop: a thermocouple whose reading drops (docs/sim/TC_DROP_STUDY.md). KILN_TUBE_PART=tcdrop KILN_TUBE_CFG=2 (tube, tau 60: the owner's setting).
 * KILN_TUBE_TCD_ONLY=<substring list, comma separated> keeps only the cases whose label contains one of them (e.g. "j7,1 s,perm").
 * ================================================================================================================ */
static bool part_explicit(const char *p)
{
    const char *e = getenv("KILN_TUBE_PART");
    return e && *e && strcmp(e, "all") != 0 && strstr(e, p) != NULL;
}
static bool tcd_sel(const char *label)
{
    const char *e = getenv("KILN_TUBE_TCD_ONLY");
    if (!e || !*e) return true;
    char b[256];
    snprintf(b, sizeof(b), "%s", e);
    for (char *tok = strtok(b, ","); tok; tok = strtok(NULL, ",")) if (strstr(label, tok)) return true;
    return false;
}
typedef struct { const char *name; bool peak; float at_c; } tcd_pt_t;
typedef struct { const char *name; int kind; float step; } tcd_kind_t;
typedef struct { const char *name; int zone; uint8_t mask; bool one_zone; } tcd_zset_t;
static const char *s_tcd_row_pattern; /* tcdflap: shown in the duration column instead of the single duration */
static void tcd_row(const char *sched, const char *pt, const tcd_kind_t *k, const tcd_zset_t *zs, long dur, bool tested_dur_le10, const fire_out_t *o, const fire_out_t *base)
{
    char dstr[24], det[48] = "-", flags[8] = "", trips[200];
    if (s_tcd_row_pattern) snprintf(dstr, sizeof(dstr), "%s", s_tcd_row_pattern); else if (dur == 0) snprintf(dstr, sizeof(dstr), "perm"); else snprintf(dstr, sizeof(dstr), "%ld s", dur);
    trip_summary(&o->g, o->inj_t, 1e18, trips, sizeof(trips));
    char cone[160] = "-";
    double dS[NZ] = {0}, dL[NZ] = {0};
    bool cone_changed = false;
    if (o->cone_ok && !o->cone_cut && base && base->cone_ok) {
        for (int i = 0; i < NZ; i++) {
            dS[i] = o->cone_end[0][i] - base->cone_end[0][i], dL[i] = o->cone_end[3][i] - base->cone_end[3][i];
            if (fabs(dS[i]) > 0.05 || fabs(dL[i]) > 0.05) cone_changed = true;
        }
        snprintf(cone, sizeof(cone), "%+.2f/%+.2f/%+.2f ; %+.2f/%+.2f/%+.2f", dS[0], dS[1], dS[2], dL[0], dL[1], dL[2]);
    } else if (o->cone_cut) snprintf(cone, sizeof(cone), "run aborted");
    const bool rt = o->rt_entries > 0;
    if (o->tripped) snprintf(det, sizeof(det), "%s %s z%d at %.0f s", o->trip_pico ? "Pico" : "ESP", o->trip_pico ? pico_reason_name(o->trip_reason) : esp_reason_name(o->trip_reason), o->trip_zone, o->trip_t);
    else if (rt) snprintf(det, sizeof(det), "ride-through at %.0f s", o->first_rt_t - o->inj_t);
    if (tested_dur_le10 && (o->tripped || rt || cone_changed)) snprintf(flags, sizeof(flags), "%s%s%s", o->tripped ? "F" : "", rt ? "R" : "", cone_changed ? "C" : "");
    printf("| %s | %s | %s | %s | %s | %s | %s | %d/%d | %d/%d | %.0f | %s | %s |\n", sched, pt, k->name, zs->name, dstr, o->tripped ? "FAULT" : (rt ? "ride-through" : "continues"), det,
           o->rt_entries, o->rt_exits, o->held_ev, o->held_longest_s, (double)o->s_max_inj_any, cone, flags[0] ? flags : "");
    (void)trips;
}
static void part_tcdrop(void)
{
    const int ci = 2; /* tube, tau 60 */
    printf("\n## tcdrop: a zone thermocouple reading that drops (invalid / stepped low / ambient / stale), owner kiln, tube tau 60\n");
    sfe_zone_t z[SFE_MAX_ZONES];
    bool fz_on;
    if (!s_at_out[ci].ran || !gains_for(ci, z, &fz_on)) { printf("(no accepted gains for config %d: run with KILN_TUBE_CFG=2)\n", ci); return; }
    static const tcd_pt_t pts[] = {{"300 C ramp", false, 300.0f}, {"900 C ramp", false, 900.0f}, {"peak hold (60 s in)", true, 0.0f}};
    static const tcd_kind_t kinds[] = {{"invalid (open circuit)", TCD_OPEN, 0.0f}, {"step -50 C", TCD_STEP, 50.0f}, {"step -200 C", TCD_STEP, 200.0f}, {"to ambient", TCD_AMB, 0.0f}, {"stale (3 s held, then invalid)", TCD_STALE, 0.0f}};
    static const tcd_zset_t zsets[] = {{"one zone (bottom)", 0, 0x1, false}, {"J7 zone (mid)", 1, 0x2, false}, {"all zones", 1, 0x7, false}, {"one-zone kiln", 0, 0x1, true}};
    static const long durs[] = {1, 3, 10, 30, 120, 0};
    static const char *const sched_label[2] = {"6", "10"};
    printf("\nColumns: extra cones vs the undisturbed run of the same schedule, at the end of the hold, S (true field) / L (load) per zone bottom/mid/top; peak = max true field of any zone from the injection to the end of the run (after a trip: the free cool). F = faulted or tripped, R = entered ride-through, C = cone result moved by more than 0.05 cone: only marked for disturbances of 10 s or less. Entries/exits = ride-through.\n");
    printf("\n| schedule | where | disturbance | zones | duration | outcome | detected by | RT in/out | held ev/longest s | peak true (C) | extra cone S ; L | forbidden (<= 10 s) |\n|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    for (int si = 0; si < 2; si++) {
        for (int zi = 0; zi < 4; zi++) {
            const tcd_zset_t *zs = &zsets[zi];
            s_tcd_one_zone = zs->one_zone;
            sfe_seg_t seg[6];
            float pk;
            const bool candle = si == 1;
            const int ns = sched_cone(sched_label[si], candle, candle ? 100.0f : 150.0f, 1, &pk, seg);
            fire_out_t base;
            bool have_base = false;
            for (int pi = 0; pi < (si == 0 ? 3 : 1); pi++) {
                tcd_pt_t pt = si == 0 ? pts[pi] : (tcd_pt_t){"1250 C", false, 1250.0f};
                for (int ki = 0; ki < 5; ki++) {
                    for (size_t di = 0; di < sizeof(durs) / sizeof(durs[0]); di++) {
                        if (si == 1 && durs[di] != 0) continue; /* 1250 C: the permanent cases only */
                        char label[200];
                        snprintf(label, sizeof(label), "%s %s %s %s %s", si ? "cone10" : "cone6", pt.name, kinds[ki].name, zs->name, durs[di] ? (durs[di] == 1 ? "1 s" : "dur") : "perm");
                        {   /* the duration appears as text in the filter label too */
                            char dl[24];
                            if (durs[di]) snprintf(dl, sizeof(dl), "d%ld s", durs[di]); else snprintf(dl, sizeof(dl), "perm");
                            snprintf(label, sizeof(label), "%s %s %s %s %s", si ? "cone10" : "cone6", pt.name, kinds[ki].name, zs->name, dl);
                        }
                        if (!tcd_sel(label)) continue;
                        if (!have_base) {
                            s_witness_seg = ns - 1;
                            firing(&k_cfgs[ci], z, fz_on, seg, ns, NULL, 0.0, cone_index(sched_label[si]), 60.0, &base);
                            s_witness_seg = -1;
                            have_base = true;
                            printf("| %s | undisturbed (%s) | - | - | - | completes | - | 0/0 | %.0f | - | |\n", sched_label[si], zs->one_zone ? "one-zone kiln" : "three zones", (double)base.s_max_any);
                        }
                        fault_spec_t fs = {F_TCD, zs->zone, pt.at_c, pt.peak, false, 0.0f, kinds[ki].kind, kinds[ki].step, durs[di], zs->mask, 60.0f};
                        fire_out_t o;
                        s_witness_seg = ns - 1;
                        firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 3600.0, cone_index(sched_label[si]), 60.0, &o);
                        s_witness_seg = -1;
                        if (!o.injected) { printf("| %s | %s | %s | %s | %s | (not injected) |\n", sched_label[si], pt.name, kinds[ki].name, zs->name, durs[di] ? "timed" : "perm"); continue; }
                        tcd_row(sched_label[si], pt.name, &kinds[ki], zs, durs[di], durs[di] != 0 && durs[di] <= 10, &o, &base);
                        fflush(stdout);
                    }
                }
            }
        }
    }
    s_tcd_one_zone = false;
    memset(&s_tcd, 0, sizeof(s_tcd));
}

/* tcdflap (M1, 2026-12-20): a flapping connector. The same dropout repeats for the rest of the run, so the hold allowance (a leaky bucket: full 15 s, 1 s spent per held
 * second, 0.25 s refilled per good second) decides whether it is carried or reaches guard 6 and ride-through. Cone 6, 900 C ramp point; bottom zone (non-J7) and the J7 zone. */
static void part_tcdrop_flap(void)
{
    const int ci = 2;
    printf("\n## tcdflap: a thermocouple that drops out again and again (hold allowance 15 s, refill 0.25 s per good second), owner kiln, tube tau 60, cone 6 schedule, from 900 C\n");
    sfe_zone_t z[SFE_MAX_ZONES];
    bool fz_on;
    if (!s_at_out[ci].ran || !gains_for(ci, z, &fz_on)) { printf("(no accepted gains for config %d: run with KILN_TUBE_CFG=2)\n", ci); return; }
    static const struct { const char *name; long dur, period; } pat[] = {
        {"2 s out / 20 s", 2, 20}, {"5 s out / 20 s", 5, 20}, {"10 s out / 20 s", 10, 20}, {"14 s out / 15 s", 14, 15}};
    static const tcd_zset_t zsets[] = {{"one zone (bottom)", 0, 0x1, false}, {"J7 zone (mid)", 1, 0x2, false}};
    static const tcd_kind_t kopen = {"invalid (open circuit), repeating", TCD_OPEN, 0.0f};
    printf("\n| schedule | where | disturbance | zones | pattern | outcome | detected by | RT in/out | held ev/longest s | peak true (C) | extra cone S ; L | |\n|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    float pk;
    sfe_seg_t seg[6];
    const int ns = sched_cone("6", false, 150.0f, 1, &pk, seg);
    fire_out_t base;
    s_witness_seg = ns - 1;
    firing(&k_cfgs[ci], z, fz_on, seg, ns, NULL, 0.0, cone_index("6"), 60.0, &base);
    s_witness_seg = -1;
    for (int zi = 0; zi < 2; zi++) {
        s_tcd_one_zone = false;
        for (size_t p = 0; p < sizeof(pat) / sizeof(pat[0]); p++) {
            char label[160];
            snprintf(label, sizeof(label), "cone6 900 C %s %s", zsets[zi].name, pat[p].name);
            if (!tcd_sel(label)) continue;
            fault_spec_t fs = {F_TCD, zsets[zi].zone, 900.0f, false, false, 0.0f, TCD_OPEN, 0.0f, pat[p].dur, zsets[zi].mask, 60.0f, pat[p].period};
            fire_out_t o;
            s_witness_seg = ns - 1;
            firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 3600.0, cone_index("6"), 60.0, &o);
            s_witness_seg = -1;
            if (!o.injected) { printf("| 6 | 900 C | %s | %s | %s | (not injected) |\n", kopen.name, zsets[zi].name, pat[p].name); continue; }
            s_tcd_row_pattern = pat[p].name;
            tcd_row("6", "900 C ramp", &kopen, &zsets[zi], 0, false, &o, &base);
            s_tcd_row_pattern = NULL;
            fflush(stdout);
        }
    }
    memset(&s_tcd, 0, sizeof(s_tcd));
}


/* tcdreal (2026-12-20, owner kiln facts): the real kiln has no stored model (its autotune aborted in bring-up), so the hold runs with the no-model fall threshold (100 C
 * in 5 s); protection tubes, first responses Top 137 / Mid 141 / Bot 227 s, cold heating 6-7 C/min at full power (the stock owner preset is about 3x faster), zone Mid = J7.
 * The preset row: the stock owner kiln with 3x the thermal mass per zone (KILN_TUBE_REAL_SCALE), tube tau 60, the real module between the sensor and the engine/controller.
 * A 3 s and a 10 s open circuit on each zone, (a) during an all-zones autotune bring-up (stored result against the undisturbed run) and (b) in a firing. */
typedef struct { bool on; int zone; long t0_ms, dur_ms, period_ms; uint32_t anchor_ms; bool have_anchor; int calls; int held_n; uint32_t last_ms; } real_dist_t;
static real_dist_t s_real;
static void real_snap_post(profile_exec_at_snapshot_t *snap)
{
    if (!s_real.on) return;
    const uint32_t now = g_test_stub_tick;
    if (!s_real.have_anchor) { s_real.anchor_ms = now; s_real.have_anchor = true; tc_hold_bank_reset(); }
    s_real.calls++;
    s_real.last_ms = now;
    const long rel = (long)(now - s_real.anchor_ms);
    float raw[TC_HOLD_CH];
    bool ok[TC_HOLD_CH];
    bool held[TC_HOLD_CH];
    for (int i = 0; i < TC_HOLD_CH; i++) { raw[i] = NAN; ok[i] = false; held[i] = false; tc_hold_bank_set_threshold((uint8_t)i, 0.0f); }
    for (int z = 0; z < NZ && z < TC_HOLD_CH; z++) {
        if (!snap->zone[z].active) continue;
        raw[z] = snap->zone[z].reading_c;
        ok[z] = snap->zone[z].reading_valid && !(z == s_real.zone && rel >= s_real.t0_ms && ((s_real.period_ms > 0 ? (rel - s_real.t0_ms) % s_real.period_ms : (rel - s_real.t0_ms)) < s_real.dur_ms));
        tc_hold_bank_set_threshold((uint8_t)z, tc_hold_threshold_c(isfinite(raw[z]) ? raw[z] : 0.0f, 20.0f, 0.0f, false)); /* no stored model */
    }
    tc_hold_bank_apply(raw, ok, held, NZ, now);
    for (int z = 0; z < NZ && z < TC_HOLD_CH; z++) {
        if (!snap->zone[z].active) continue;
        snap->zone[z].reading_valid = ok[z];
        snap->zone[z].reading_held = held[z];
        if (held[z]) s_real.held_n++;
        if (ok[z]) snap->zone[z].reading_c = raw[z];
    }
}
static void part_tcdrop_real(void)
{
    const int ci = 2;
    const char *es = getenv("KILN_TUBE_REAL_SCALE");
    s_real_scale = es ? (float)atof(es) : 1.5f;
    printf("\n## tcdreal: the owner's real kiln (no stored model: fall threshold 100 C in 5 s; tubed; thermal mass x%.1f of the stock preset), 3 s and 10 s open circuit per zone\n", (double)s_real_scale);
    run_autotune(ci);
    static at_out_t base;
    base = s_at_out[ci];
    printf("\nundisturbed all-zones autotune: state %d flags 0x%03X; K est (C/s at full power) %.4f / %.4f / %.4f = cold heating %.1f / %.1f / %.1f C/min; L meas %.0f / %.0f / %.0f s\n",
           (int)base.o.state, (unsigned)base.o.flags, (double)base.k_est[0], (double)base.k_est[1], (double)base.k_est[2],
           (double)(base.k_est[0] * 60.0f), (double)(base.k_est[1] * 60.0f), (double)(base.k_est[2] * 60.0f), (double)base.l_meas[0], (double)base.l_meas[1], (double)base.l_meas[2]);
    static const char *zn[] = {"Top (zone 0)", "Mid = J7 (zone 1)", "Bot (zone 2)"};
    printf("\n| phase | zone | open circuit | outcome | stored result vs undisturbed (K / L / first-Kp, worst relative) | held samples seen |\n|---|---|---|---|---|---|\n");
    g_fx_snap_post_hook = real_snap_post;
    for (int ph = 0; ph < 2; ph++) {
        for (int zi = 0; zi < 3; zi++) {
            for (int d = 0; d < 2; d++) {
                const long dur = d == 0 ? 3 : 10;
                memset(&s_real, 0, sizeof(s_real));
                s_real.on = true, s_real.zone = zi, s_real.dur_ms = dur * 1000;
                s_real.t0_ms = ph == 0 ? 600 * 1000 : 3600 * 1000; /* bring-up (first response phase) / later in the run (relay phase region) */
                tc_hold_bank_reset();
                run_autotune(ci);
                const at_out_t *a = &s_at_out[ci];
                double worst = 0.0;
                for (int z = 0; z < NZ; z++) {
                    const double r1 = fabs((double)a->k_est[z] - (double)base.k_est[z]) / fmax(1e-9, fabs((double)base.k_est[z]));
                    const double r2 = fabs((double)a->l_meas[z] - (double)base.l_meas[z]) / fmax(1.0, fabs((double)base.l_meas[z]));
                    const double r3 = fabs((double)a->kp_first[z] - (double)base.kp_first[z]) / fmax(1e-9, fabs((double)base.kp_first[z]));
                    worst = fmax(worst, fmax(r1, fmax(r2, r3)));
                }
                const bool same = a->o.state == base.o.state && (a->o.flags & ~AUTOTUNE_AZ_FLAG_TC_DISCARD) == base.o.flags; /* tc_discard (L3) is the flag the page shows: expected */
                printf("| %s | %s | %ld s | %s (state %d flags 0x%03X) | %.1f %% | %d held of %d snapshots |\n", ph == 0 ? "all-zones bring-up (600 s in)" : "all-zones run (3600 s in)", zn[zi], dur,
                       same ? ((a->o.flags & AUTOTUNE_AZ_FLAG_TC_DISCARD) ? "completes like the undisturbed run, no abort; flag tc_discard set" : "completes like the undisturbed run, no abort") : "DIFFERS from the undisturbed run", (int)a->o.state, (unsigned)a->o.flags, worst * 100.0, s_real.held_n, s_real.calls);
                fflush(stdout);
            }
        }
    }
    /* tcdrop H1: the flapping connector for the whole session (2 s out per 20 s) on every zone in turn: each zone's stored k', tau and L either equals the undisturbed run's
     * within 10 % or the zone is refused with a plain flag (tc_dropout / no k'); never a biased number. */
    printf("\n| phase | zone | pattern | outcome | per zone: stored k' / tau / L against the undisturbed run |\n|---|---|---|---|---|\n");
    for (int zi = 0; zi < 3; zi++) {
        memset(&s_real, 0, sizeof(s_real));
        s_real.on = true, s_real.zone = zi, s_real.dur_ms = 2000, s_real.period_ms = 20000, s_real.t0_ms = 0;
        tc_hold_bank_reset();
        run_autotune(ci);
        const at_out_t *a = &s_at_out[ci];
        char cell[3][120];
        bool never_biased = true;
        for (int zq = 0; zq < NZ; zq++) {
            const az_result_t *r = &a->res[zq], *b = &base.res[zq];
            const bool refused = !a->res_ok[zq] || r->kind == AUTOTUNE_AZ_RES_REFUSED || (r->flags & (AUTOTUNE_AZ_RF_TC_DROPOUT | AUTOTUNE_AZ_RF_NO_KPRIME)) != 0u;
            bool same = a->res_ok[zq] && base.res_ok[zq] && isfinite(r->kprime) && isfinite(b->kprime) && b->kprime > 0.0f && fabs((double)r->kprime / (double)b->kprime - 1.0) < 0.10 &&
                        isfinite(r->tau_s) && isfinite(b->tau_s) && b->tau_s > 0.0f && fabs((double)r->tau_s / (double)b->tau_s - 1.0) < 0.10 &&
                        isfinite(r->kp) && isfinite(b->kp) && b->kp > 0.0f && fabs((double)r->kp / (double)b->kp - 1.0) < 0.10 && isfinite(r->ti_s) && isfinite(b->ti_s) && fabs((double)r->ti_s / (double)b->ti_s - 1.0) < 0.10; /* the stored gains (what can over-fire) are compared; the raw L is printed */
            if (!same && !(refused && (r->flags & AUTOTUNE_AZ_RF_TC_DROPOUT) != 0u) && !(a->res_ok[zq] && r->kind == AUTOTUNE_AZ_RES_REFUSED) &&
                !(r->flags & AUTOTUNE_AZ_RF_NO_KPRIME)) never_biased = false;
            snprintf(cell[zq], sizeof(cell[zq]), "z%d %s (k' %.5f / %.5f, tau %.0f / %.0f, L %.0f / %.0f, Kp %.4f / %.4f, flags 0x%X)", zq, same ? "equal" : (refused ? "refused/withheld" : "DIFFERS"),
                     (double)r->kprime, (double)b->kprime, (double)r->tau_s, (double)b->tau_s, (double)r->l_s, (double)b->l_s, (double)r->kp, (double)b->kp, (unsigned)r->flags);
        }
        TEST_CHECK(never_biased, "tcdreal flapping 2 s / 20 s for the whole session: every stored zone equals the undisturbed run or is withheld with a plain flag, never a biased value");
        TEST_CHECK(a->o.state == base.o.state, "tcdreal flapping: the run ends the way the undisturbed run does (no abort from the hold)");
        TEST_CHECK(a->res_ok[zi] && (a->res[zi].flags & AUTOTUNE_AZ_RF_TC_DROPOUT) != 0u && !isfinite(a->res[zi].kprime),
                   "tcdreal flapping: the zone whose thermocouple flapped for the whole session has no k' (a 10 min window always holds a slot): withheld with the tc_dropout flag, never a number");
        printf("| all-zones run | %s | 2 s out / 20 s, whole session | state %d (undisturbed %d), %d held | %s; %s; %s |\n", zn[zi], (int)a->o.state, (int)base.o.state, s_real.held_n, cell[0], cell[1], cell[2]);
        fflush(stdout);
    }
    g_fx_snap_post_hook = NULL;
    s_real.on = false;
    s_at_out[ci] = base;
    tc_hold_bank_reset();
    /* (b) a firing: cone 6 schedule, 900 C ramp point, no stored model (fall threshold 100 C) */
    printf("\n| schedule | where | disturbance | zones | duration | outcome | detected by | RT in/out | held ev/longest s | peak true (C) | extra cone S ; L | |\n|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    sfe_zone_t z[SFE_MAX_ZONES];
    bool fz_on;
    if (!gains_for(ci, z, &fz_on)) { printf("(no accepted gains at this scale)\n"); return; }
    static const tcd_zset_t zsets[] = {{"Top (zone 0)", 0, 0x1, false}, {"Mid = J7 (zone 1)", 1, 0x2, false}, {"Bot (zone 2)", 2, 0x4, false}};
    static const tcd_kind_t kopen = {"invalid (open circuit)", TCD_OPEN, 0.0f};
    float pk;
    sfe_seg_t seg[6];
    const int ns = sched_cone("6", false, 150.0f, 1, &pk, seg);
    fire_out_t basef;
    s_tcd_no_model = true;
    s_witness_seg = ns - 1;
    firing(&k_cfgs[ci], z, fz_on, seg, ns, NULL, 0.0, cone_index("6"), 60.0, &basef);
    s_witness_seg = -1;
    for (int zi = 0; zi < 3; zi++) {
        for (int d = 0; d < 2; d++) {
            const long dur = d == 0 ? 3 : 10;
            fault_spec_t fs = {F_TCD, zsets[zi].zone, 900.0f, false, false, 0.0f, TCD_OPEN, 0.0f, dur, zsets[zi].mask, 60.0f, 0};
            fire_out_t o;
            s_witness_seg = ns - 1;
            firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 3600.0, cone_index("6"), 60.0, &o);
            s_witness_seg = -1;
            if (!o.injected) { printf("| 6 | 900 C | %s | %s | %ld s | (not injected) |\n", kopen.name, zsets[zi].name, dur); continue; }
            tcd_row("6", "900 C ramp", &kopen, &zsets[zi], dur, true, &o, &basef);
            fflush(stdout);
        }
    }
    s_tcd_no_model = false;
    memset(&s_tcd, 0, sizeof(s_tcd));
    s_real_scale = 1.0f;
}
/* How fast can a zone's MEASURED reading legitimately fall? Heat cut (K4 open) and a lid opening (extra loss on every zone, elements still driven) at 300 /
 * 900 / 1250 C on the cone 10 schedule: the worst-zone fall over 1 / 5 / 30 / 120 s windows after the event. The reference for an "implausibly fast fall"
 * threshold (docs/sim/TC_DROP_STUDY.md); natural = 60 (T - 20) / tau_model, the rate thermal_guard_natural_cool_rate() gives guard 4. */
static void part_tcdrop_cool(void)
{
    const int ci = 2;
    sfe_zone_t z[SFE_MAX_ZONES];
    bool fz_on;
    printf("\n## tcdrop: how fast does a legitimate reading fall (tube tau 60, cone 10 schedule)\n");
    if (!s_at_out[ci].ran || !gains_for(ci, z, &fz_on)) { printf("(no accepted gains)\n"); return; }
    static const struct { const char *name; fault_t f; float x; } ev[] = {{"K4 open (heat cut)", F_K4_OPEN, 0.0f}, {"lid open, +20 W/C per zone", F_LID, 20.0f}, {"lid open, +100 W/C per zone", F_LID, 100.0f}, {"lid open, +400 W/C per zone", F_LID, 400.0f}};
    static const float temps[] = {300.0f, 900.0f, 1250.0f};
    sfe_seg_t seg[6];
    float pk;
    const int ns = sched_cone("10", true, 100.0f, 1, &pk, seg);
    printf("\n| event | at (C) | natural cool rate (C/min) | worst fall 1 s (C) | 5 s | 30 s | 120 s | equivalent C/min over 30 s | hold episodes | ride-through entries |\n|---|---|---|---|---|---|---|---|---|---|\n");
    for (size_t e = 0; e < sizeof(ev) / sizeof(ev[0]); e++) {
        for (size_t k = 0; k < sizeof(temps) / sizeof(temps[0]); k++) {
            fault_spec_t fs = {ev[e].f, 1, temps[k], false, false, 0.0f, 0, ev[e].x, 0, 0x7, 0.0f};
            fire_out_t o;
            firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 600.0, -1, 60.0, &o);
            if (!o.injected) continue;
            const double nat = z[1].ff_tau_s > 0.0f ? 60.0 * (double)(temps[k] - 20.0f) / (double)z[1].ff_tau_s : 0.0;
            printf("| %s | %.0f | %.1f | %.1f | %.1f | %.1f | %.1f | %.1f | %d | %d |\n", ev[e].name, (double)temps[k], nat, (double)o.fall_max[0], (double)o.fall_max[1], (double)o.fall_max[2], (double)o.fall_max[3], (double)o.fall_max[2] * 2.0, o.held_ev, o.rt_entries);
            fflush(stdout);
        }
    }
}

/* The safety processor on its own (the real safety_guards.c, 1 Hz): its own thermocouple J7 invalid / stepped low for d seconds at 900 C and 1250 C, owner
 * kiln (J7 is also zone Mid: s2_only_zone_count = 1) and J7 separate (0). When does S5 warn, when does it trip, does S8 trip on the reading's return,
 * does the S12 cold-junction path move? A NaN own reading with the OPEN bit is an open circuit; without a bit it is a stale sample. */
static void part_tcdrop_pico(void)
{
    printf("\n## tcdrop: the safety processor alone (real safety_guards.c at 1 Hz), own thermocouple J7 disturbed for d seconds, then restored\n");
    printf("\n| J7 is | disturbance | at (C) | d (s) | S5 warn after (s) | trip | S8 on return | S12 warn |\n|---|---|---|---|---|---|---|---|\n");
    static const struct { const char *name; int kind; float step; } dk[] = {{"open circuit (OPEN bit)", TCD_OPEN, 0.0f}, {"stale (invalid, no fault bit)", TCD_STALE, 0.0f}, {"step -50 C", TCD_STEP, 50.0f}, {"step -200 C", TCD_STEP, 200.0f}};
    static const long dd[] = {1, 3, 5, 10, 30, 59, 61, 120};
    static const float at[] = {900.0f, 1250.0f};
    for (int own_zone = 1; own_zone >= 0; own_zone--) {
        for (size_t k = 0; k < sizeof(dk) / sizeof(dk[0]); k++) {
            for (size_t a = 0; a < sizeof(at) / sizeof(at[0]); a++) {
                for (size_t di = 0; di < sizeof(dd) / sizeof(dd[0]); di++) {
                    safety_guard_state_t ps;
                    safety_guard_cfg_t pc;
                    memset(&pc, 0, sizeof(pc));
                    safety_guards_reset(&ps);
                    pc.tc_placement_valid = true, pc.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED, pc.abs_max_temp_c = KILN_MAX_C, pc.max_rate_c_per_min = S8_LIMIT;
                    pc.zone_ct_channel[0] = 0, pc.zone_ct_channel[1] = 1, pc.zone_ct_channel[2] = 2, pc.zone_ct_channel_valid = true;
                    double warn_t = -1.0, trip_t = -1.0;
                    int trip_reason = 0, s8 = 0;
                    bool s12 = false;
                    const long pre = 300, post = 400;
                    for (long t = 0; t < pre + dd[di] + post && trip_t < 0.0; t++) {
                        float tc = at[a];
                        bool bad = t >= pre && t < pre + dd[di];
                        uint8_t fb = 0;
                        bool valid = true;
                        if (bad) {
                            if (dk[k].kind == TCD_OPEN) { tc = NAN, valid = false, fb = SAFETY_THERMO_FAULT_OPEN; }
                            else if (dk[k].kind == TCD_STALE) { tc = NAN, valid = false; }
                            else tc -= dk[k].step;
                        }
                        safety_guard_input_t pi;
                        memset(&pi, 0, sizeof(pi));
                        pi.tc_valid = valid, pi.tc_c = tc, pi.fault_bits = fb, pi.cj_c = 30.0f, pi.heat_commanded = true, pi.context_valid = true, pi.zone_count = 3;
                        pi.s2_only_zone_count = own_zone ? 1u : 0u;
                        for (int i = 0; i < 3; i++) if (!(own_zone && i == 1)) { pi.zone_ok[i] = true, pi.zone_c[i] = at[a]; }
                        pi.zone_working_count = own_zone ? 2u : 3u, pi.zone_hot_max_c = at[a], pi.nearest_zone_measured_c = at[a], pi.max_zone_setpoint_c = at[a];
                        pi.relay_commanded_recently = true, pi.relay_commanded_continuously = true, pi.current_sensing_commissioned = true, pi.link_up = true;
                        for (int i = 0; i < 3; i++) pi.amps[i] = 5.0f, pi.amps_valid[i] = true, pi.relay_commanded_now_for_ct[i] = true, pi.relay_commanded_now_for_zone[i] = true;
                        pi.any_current_present = true, pi.dt_s = 1.0f;
                        if (safety_guards_tick(&ps, &pc, &pi)) { trip_t = (double)t - (double)pre, trip_reason = (int)ps.reason; }
                        if (warn_t < 0.0 && ps.s5_warn) warn_t = (double)t - (double)pre;
                        if (ps.s12_warn) s12 = true;
                        if (t >= pre + dd[di] && ps.reason == SAFETY_TRIP_RATE) s8++;
                    }
                    char w[24] = "-", tr[64] = "none";
                    if (warn_t >= 0.0) snprintf(w, sizeof(w), "%.0f", warn_t);
                    if (trip_t >= 0.0) snprintf(tr, sizeof(tr), "%s at %.0f s", pico_reason_name(trip_reason), trip_t);
                    printf("| %s | %s | %.0f | %ld | %s | %s | %s | %s |\n", own_zone ? "zone Mid (owner kiln)" : "separate TC", dk[k].name, (double)at[a], dd[di], w, tr, (s8 || (trip_t >= 0.0 && trip_reason == (int)SAFETY_TRIP_RATE)) ? "TRIP" : "no", s12 ? "yes" : "no");
                }
            }
        }
    }
}

/* Pins of TODAY's behaviour (phase 1 of the tcdrop task; a later change deliberately inverts the ones marked): KILN_TUBE_PART=tcdpins KILN_TUBE_CFG=2. */
static void tcd_pin_one(const char *name, int zone, uint8_t mask, int kind, float step, long dur, float at_c, bool one_zone, fire_out_t *o, fire_out_t *base)
{
    const int ci = 2;
    sfe_zone_t z[SFE_MAX_ZONES];
    bool fz_on;
    memset(o, 0, sizeof(*o));
    if (!gains_for(ci, z, &fz_on)) { TEST_CHECK(false, "tcd pin: gains available"); return; }
    s_tcd_one_zone = one_zone;
    sfe_seg_t seg[6];
    float pk;
    const int ns = sched_cone("6", false, 150.0f, 1, &pk, seg);
    if (base) { s_witness_seg = ns - 1; firing(&k_cfgs[ci], z, fz_on, seg, ns, NULL, 0.0, cone_index("6"), 60.0, base); s_witness_seg = -1; }
    fault_spec_t fs = {F_TCD, zone, at_c, false, false, 0.0f, kind, step, dur, mask, 60.0f};
    s_witness_seg = ns - 1;
    firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 3600.0, cone_index("6"), 60.0, o);
    s_witness_seg = -1;
    s_tcd_one_zone = false;
    char m[200];
    printf("  pin %-44s trip=%d reason=%d(%s) z=%d t=%.0f inj=%.0f rt=%d held=%d/%d peak=%.0f\n", name, (int)o->tripped, o->trip_reason, o->tripped ? esp_reason_name(o->trip_reason) : "-", o->trip_zone, o->trip_t, o->inj_t, o->rt_entries, o->held_ev, o->held_longest_s, (double)o->s_max_inj_any);
    snprintf(m, sizeof(m), "tcd pin %s: the disturbance was injected", name);
    TEST_CHECK(o->injected, m);
}
/* A real lid opening (extra loss on every zone, F_LID) with the hold active: the fall is shared by every zone, so nothing is held. */
static void tcd_pin_lid(const char *name, float w_per_c, float at_c, fire_out_t *o)
{
    const int ci = 2;
    sfe_zone_t z[SFE_MAX_ZONES];
    bool fz_on;
    memset(o, 0, sizeof(*o));
    if (!gains_for(ci, z, &fz_on)) { TEST_CHECK(false, "tcd lid pin: gains available"); return; }
    s_tcd_one_zone = false;
    sfe_seg_t seg[6];
    float pk;
    const int ns = sched_cone("6", false, 150.0f, 1, &pk, seg);
    fault_spec_t fs = {F_LID, 1, at_c, false, false, 0.0f, 0, w_per_c, 0, 0x7, 60.0f};
    s_witness_seg = ns - 1;
    firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 1800.0, cone_index("6"), 60.0, o);
    s_witness_seg = -1;
    printf("  pin %-44s trip=%d held=%d/%d rt=%d\n", name, (int)o->tripped, o->held_ev, o->held_longest_s, o->rt_entries);
    TEST_CHECK(o->injected, name);
}
/* g4below (H1): a reading that falls out of the band for good must still reach guard 4 at dev's time. The harness gives the guard the duty computed from the SAME reading
 * (sfe_cfg.trace_after_pid, the executor's order), so the fault's first out-of-band tick carries the duty the firmware would have. The J7 zone has no ride-through
 * (guard 4 at 615 s on dev, 961 C true peak); a one-zone kiln has no cross-check (guard 4 at 601 s on dev, 964 C). Dev, same order: 615 and 601 s. A relief that took
 * these over (guard 1 at 819 s, the Pico at 784 s were measured on the first draft) would lengthen excess-heat detection. Default run (about 10 s). */
static void part_falselow_pins(void)
{
    fire_out_t o, b;
    printf("\n## g4below: permanent false-low step -200 C, guard 4 at dev's time\n");
    s_tcd_hold = true;
    tcd_pin_one("falselow -200 C step, J7 zone", 1, 0x2, TCD_STEP, 200.0f, 0, 900.0f, false, &o, &b);
    TEST_CHECK(o.tripped && o.trip_reason == THERMAL_GUARD_TRIP_DRIFT && !o.trip_pico && o.trip_t >= 613.0 && o.trip_t <= 617.0 && o.rt_entries == 0,
               "g4below: permanent -200 C step on the J7 zone: guard 4 trips at dev's 615 s (not later, not another guard)");
    tcd_pin_one("falselow -200 C step, one-zone kiln", 0, 0x1, TCD_STEP, 200.0f, 0, 900.0f, true, &o, &b);
    TEST_CHECK(o.tripped && o.trip_reason == THERMAL_GUARD_TRIP_DRIFT && !o.trip_pico && o.trip_t >= 599.0 && o.trip_t <= 603.0,
               "g4below: permanent -200 C step on a one-zone kiln: guard 4 trips at dev's 601 s, before the Pico");
}

static void part_tcdpins(void)
{
    printf("\n## tcdrop pins (the reading hold as built; the last group runs with the hold OFF = the behaviour before it)\n");
    fire_out_t o, b;
    s_tcd_hold = true;
    tcd_pin_one("1 s open circuit, bottom zone", 0, 0x1, TCD_OPEN, 0.0f, 1, 900.0f, false, &o, &b);
    TEST_CHECK(!o.tripped && o.rt_entries == 0, "pin: one invalid sample neither trips nor enters ride-through");
    tcd_pin_one("3 s open circuit, bottom zone", 0, 0x1, TCD_OPEN, 0.0f, 3, 900.0f, false, &o, &b);
    TEST_CHECK(!o.tripped && o.rt_entries == 0 && o.held_ev == 1, "pin: 3 s open circuit on one of three zones is held: no ride-through entry (it spent one of the 3 before), one event counted");
    tcd_pin_one("10 s open circuit, J7 zone", 1, 0x2, TCD_OPEN, 0.0f, 10, 900.0f, false, &o, &b);
    TEST_CHECK(!o.tripped && o.rt_entries == 0 && o.held_ev == 1 && o.held_longest_s >= 10, "pin: 10 s open circuit on the J7 zone no longer faults the run");
    tcd_pin_one("10 s open circuit, all zones", 1, 0x7, TCD_OPEN, 0.0f, 10, 900.0f, false, &o, &b);
    TEST_CHECK(!o.tripped && o.rt_entries == 0, "pin: 10 s open circuit on every zone no longer faults the run");
    tcd_pin_one("10 s open circuit, one-zone kiln", 0, 0x1, TCD_OPEN, 0.0f, 10, 900.0f, true, &o, &b);
    TEST_CHECK(!o.tripped && o.rt_entries == 0, "pin: 10 s open circuit on a one-zone kiln no longer faults the run");
    tcd_pin_one("14 s stale reading, J7 zone", 1, 0x2, TCD_STALE, 0.0f, 14, 900.0f, false, &o, &b);
    TEST_CHECK(!o.tripped && o.rt_entries == 0, "pin: a reading stale for 14 s on the J7 zone is held (3 s of age limit + hold)");
    tcd_pin_one("20 s open circuit, J7 zone", 1, 0x2, TCD_OPEN, 0.0f, 20, 900.0f, false, &o, &b);
    TEST_CHECK(o.tripped && o.trip_t >= 16.0 && o.trip_t <= 20.0 && !o.trip_pico, "pin: 20 s open circuit on the J7 zone faults the run, as before, 3 reads after the 15 s hold");
    tcd_pin_one("20 s open circuit, bottom zone", 0, 0x1, TCD_OPEN, 0.0f, 20, 900.0f, false, &o, &b);
    TEST_CHECK(!o.tripped && o.rt_entries == 1, "pin: 20 s open circuit on one of three zones enters ride-through once, after the hold");
    tcd_pin_one("10 s -200 C step, bottom zone", 0, 0x1, TCD_STEP, 200.0f, 10, 900.0f, false, &o, &b);
    TEST_CHECK(!o.tripped && o.rt_entries == 0 && o.held_ev == 1 && fabs(o.cone_end[0][0] - b.cone_end[0][0]) < 0.05, "pin: a 10 s -200 C dropout is held: no trip, no ride-through, cone moves under 0.05");
    tcd_pin_one("permanent -200 C step, bottom zone", 0, 0x1, TCD_STEP, 200.0f, 0, 900.0f, false, &o, &b);
    TEST_CHECK(!o.tripped && o.rt_entries == 1 && o.rt_exits == 0, "pin: a permanent -200 C reading on a zone with neighbours ends in ride-through after the hold, no fault, and never returns while it is 275 C off the neighbours");
    tcd_pin_one("permanent -200 C step, J7 zone", 1, 0x2, TCD_STEP, 200.0f, 0, 900.0f, false, &o, &b);
    TEST_CHECK(o.rt_entries == 0 && o.tripped && o.trip_t > 500.0, "pin: the J7 zone accepts the low reading after the hold (no ride-through); guard 4 is still the backstop (600 s)");
    tcd_pin_one("permanent -200 C step, one-zone kiln", 0, 0x1, TCD_STEP, 200.0f, 0, 900.0f, true, &o, &b);
    TEST_CHECK(o.held_ev == 0 && o.rt_entries == 0, "pin: a one-zone kiln has no cross-check: the fast-fall detector is off (no hold, no ride-through); guard 4 stays the backstop");
    tcd_pin_one("permanent -50 C step, bottom zone, from 300 C", 0, 0x1, TCD_STEP, 50.0f, 0, 300.0f, false, &o, &b);
    TEST_CHECK(!o.tripped && o.rt_entries == 0 && o.s_max_inj_any > 1250.0f, "pin (a gap this does not close): a permanent -50 C reading offset trips nothing and the kiln over-fires");
    tcd_pin_one("undisturbed run, hold active (step 0 C)", 0, 0x1, TCD_STEP, 0.0f, 10, 900.0f, false, &o, &b);
    TEST_CHECK(!o.tripped && o.held_ev == 0 && o.rt_entries == 0 && fabs(o.cone_end[0][0] - b.cone_end[0][0]) == 0.0 && o.cone_end[3][2] == b.cone_end[3][2], "pin: a normal firing with the hold active has no held event and the cone result is bit-identical");
    tcd_pin_lid("lid +400 W/C per zone at 900 C (shared fall)", 400.0f, 900.0f, &o);
    TEST_CHECK(o.held_ev == 0 && o.rt_entries == 0, "pin: a lid opening drops every zone together: no hold, no ride-through");
    tcd_pin_lid("lid +400 W/C per zone at 1200 C (shared fall)", 400.0f, 1200.0f, &o);
    TEST_CHECK(o.held_ev == 0 && o.rt_entries == 0, "pin: a lid opening at the peak: no hold, no ride-through");
    s_tcd_hold = false;
    tcd_pin_one("3 s open circuit, J7 zone (hold off)", 1, 0x2, TCD_OPEN, 0.0f, 3, 900.0f, false, &o, &b);
    TEST_CHECK(o.tripped && o.trip_t <= 4.0 && !o.trip_pico, "pin: with the hold off, 3 s open circuit on the J7 zone faults the run at the 3rd read (the old behaviour)");
    tcd_pin_one("3 s open circuit, bottom zone (hold off)", 0, 0x1, TCD_OPEN, 0.0f, 3, 900.0f, false, &o, &b);
    TEST_CHECK(!o.tripped && o.rt_entries == 1, "pin: with the hold off, 3 s open circuit on one of three zones enters ride-through (the old behaviour)");
    s_tcd_hold = true;
}

/* ========================================================================================================= * owner_real fit (docs/sim/OWNER_REAL_PRESET.md): replay the 2026-12-19 cold trace's duty history through the owner plant and fit
 * the low-temperature parameters with Nelder-Mead. KILN_TUBE_PART=ownerfit, KILN_OWNERFIT_TRACE=<csv path>;
 * KILN_OWNERFIT_SMOOTH=<odd samples, default 3> is the moving average applied to the instantaneous staggered duty column.
 * ================================================================================================================ */
#define OF_N 64
#define OF_NX 9
static int of_n, of_smooth = 3;
static double of_fix_coupling; /* KILN_OWNERFIT_COUPLING: pin the coupling ratio (profile run) */
static float of_t_s[OF_N], of_rd[OF_N][3], of_duty[OF_N][3]; /* sim zone order: 0 = bottom (trace z2), 1 = middle, 2 = top (trace z0); readings in C */
static float of_first_on[3];
static const float k_of_first_json[3] = {227.0f, 141.0f, 137.0f}; /* autotune.json az_l_meas_s, bottom / middle / top */
static int of_load(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char ln[512];
    of_n = 0;
    if (!fgets(ln, sizeof(ln), f)) { fclose(f); return 0; }
    while (of_n < OF_N && fgets(ln, sizeof(ln), f)) {
        float t, tf[3], d[3];
        if (sscanf(ln, "%f,%f,%f,%f,%f,%f,%f", &t, &tf[0], &tf[1], &tf[2], &d[0], &d[1], &d[2]) != 7) continue;
        of_t_s[of_n] = t;
        for (int z = 0; z < 3; z++) { of_rd[of_n][2 - z] = (tf[z] - 32.0f) / 1.8f; of_duty[of_n][2 - z] = d[z]; }
        of_n++;
    }
    fclose(f);
    for (int z = 0; z < 3; z++) {
        of_first_on[z] = -1.0f;
        for (int i = 0; i < of_n; i++) if (of_duty[i][z] > 0.0f) { of_first_on[z] = of_t_s[i]; break; }
    }
    return of_n;
}
static float of_duty_at(int z, double t)
{
    if (t <= of_t_s[0]) return 0.0f;
    int i = 0;
    while (i + 1 < of_n && of_t_s[i + 1] <= t) i++;
    float sm[2];
    for (int k = 0; k < 2; k++) {
        int c = i + k, h = of_smooth / 2;
        double s = 0.0;
        int n = 0;
        for (int j = c - h; j <= c + h; j++) if (j >= 0 && j < of_n) { s += of_duty[j][z]; n++; }
        sm[k] = n ? (float)(s / n) : 0.0f;
    }
    if (i + 1 >= of_n) return sm[0];
    double a = (t - of_t_s[i]) / (of_t_s[i + 1] - of_t_s[i]);
    return (float)((1.0 - a) * sm[0] + a * sm[1]);
}
static void of_apply(const double *x, sim_kiln_owner_params_t *p)
{
    sim_kiln_owner_params_real(p, SIM_OWNER_REAL_NOMINAL);
    p->ambient_c = 19.0f;
    for (int z = 0; z < 3; z++) p->zone_c_mult[z] = (float)exp(x[z]);
    p->coupling_ratio = (float)x[3];
    for (int z = 0; z < 3; z++) p->bias[z] = (float)x[4 + z];
    p->transport_s = (float)x[7];
    p->tube.tube_wire_d_mm = (float)x[8];
}
/* first response as the bring-up measures it: seconds from the zone's first duty to its reading 1 C above its starting value */
static double of_first_resp(const float *t, const float *rd, int n, float t_on)
{
    if (t_on < 0.0f) return NAN;
    float base = rd[0];
    for (int i = 0; i < n; i++) if (t[i] >= t_on && rd[i] >= base + 1.0f) {
        if (i == 0) return 0.0;
        double a = (base + 1.0 - rd[i - 1]) / (double)(rd[i] - rd[i - 1]);
        return (double)t[i - 1] + a * (double)(t[i] - t[i - 1]) - (double)t_on;
    }
    return NAN;
}
/* replay: sim readings (relative to their start) at the trace's sample times */
static bool of_replay(const sim_kiln_owner_params_t *p, float sim_rd[OF_N][3])
{
    sim_kiln_cfg_t cfg;
    if (!sim_kiln_preset_owner(p, &cfg)) return false;
    cfg.sensor_noise_c = 0.0f;
    sim_kiln_state_t st;
    memset(&st, 0, sizeof(st));
    sim_kiln_reset(&st, &cfg);
    float r0[3];
    for (int z = 0; z < 3; z++) r0[z] = sim_kiln_reading_c(&st, &cfg, z);
    int k = 0;
    for (int ts = 0; ts <= (int)of_t_s[of_n - 1]; ts++) {
        if (k < of_n && (int)of_t_s[k] == ts) {
            for (int z = 0; z < 3; z++) sim_rd[k][z] = sim_kiln_reading_c(&st, &cfg, z) - r0[z] + of_rd[0][z];
            k++;
        }
        float d[3];
        for (int z = 0; z < 3; z++) d[z] = of_duty_at(z, (double)ts);
        sim_kiln_step(&st, &cfg, d, 1.0f);
    }
    return k == of_n;
}
typedef struct { double rms[3], max[3], first[3], cost; } of_score_t;
static of_score_t of_score(const double *x)
{
    of_score_t s;
    memset(&s, 0, sizeof(s));
    sim_kiln_owner_params_t p;
    of_apply(x, &p);
    static float sr[OF_N][3];
    if (!of_replay(&p, sr)) { s.cost = 1e9; return s; }
    double tot = 0.0;
    for (int z = 0; z < 3; z++) {
        double ss = 0.0, mx = 0.0;
        float col[OF_N];
        for (int i = 0; i < of_n; i++) { double e = (double)sr[i][z] - (double)of_rd[i][z]; ss += e * e; if (fabs(e) > mx) mx = fabs(e); col[i] = sr[i][z]; }
        s.rms[z] = sqrt(ss / of_n), s.max[z] = mx;
        float colm[OF_N];
        for (int i = 0; i < of_n; i++) colm[i] = of_rd[i][z];
        double fs = of_first_resp(of_t_s, col, of_n, of_first_on[z]), fm = of_first_resp(of_t_s, colm, of_n, of_first_on[z]);
        s.first[z] = fs;
        double pen = isfinite(fs) && isfinite(fm) ? (fs - fm) / 60.0 : 5.0; /* 60 s weighs like 1 C */
        tot += ss / of_n + 0.25 * pen * pen;
    }
    {   /* physical box (soft wall): the 25 min cold trace cannot separate bias, transport, coupling and tube wires, so a
         * free fit parks them on non-physical corners (bias > 1, transport 0 s). */
        static const double lo[OF_NX] = {-0.7, -0.7, -0.7, 0.1, 0.4, 0.4, 0.4, 10.0, 1.0}, hi[OF_NX] = {1.4, 1.4, 1.4, 2.0, 0.95, 0.95, 0.95, 40.0, 4.0};
        for (int i = 0; i < OF_NX; i++) {
            double l = lo[i], h = hi[i];
            if (i == 3 && of_fix_coupling > 0.0) l = h = of_fix_coupling; /* profile run: coupling pinned */
            double v = x[i] < l ? l - x[i] : (x[i] > h ? x[i] - h : 0.0);
            tot += 400.0 * v * v / ((hi[i] - lo[i]) * (hi[i] - lo[i])) * ((i == 3 && of_fix_coupling > 0.0) ? 100.0 : 1.0);
        }
    }
    s.cost = tot;
    return s;
}
static void of_nm(double *x, const double *step, int iters, double *best)
{
    double sx[OF_NX + 1][OF_NX], f[OF_NX + 1];
    for (int i = 0; i <= OF_NX; i++) {
        memcpy(sx[i], x, sizeof(double) * OF_NX);
        if (i > 0) sx[i][i - 1] += step[i - 1];
        f[i] = of_score(sx[i]).cost;
    }
    for (int it = 0; it < iters; it++) {
        int lo = 0, hi = 0;
        for (int i = 1; i <= OF_NX; i++) { if (f[i] < f[lo]) lo = i; if (f[i] > f[hi]) hi = i; }
        int nh = (hi == 0) ? 1 : 0;
        for (int i = 0; i <= OF_NX; i++) if (i != hi && f[i] > f[nh]) nh = i;
        double c[OF_NX] = {0}, xr[OF_NX], xe[OF_NX];
        for (int i = 0; i <= OF_NX; i++) if (i != hi) for (int j = 0; j < OF_NX; j++) c[j] += sx[i][j] / OF_NX;
        for (int j = 0; j < OF_NX; j++) xr[j] = c[j] + (c[j] - sx[hi][j]);
        double fr = of_score(xr).cost;
        if (fr < f[lo]) {
            for (int j = 0; j < OF_NX; j++) xe[j] = c[j] + 2.0 * (c[j] - sx[hi][j]);
            double fe = of_score(xe).cost;
            if (fe < fr) { memcpy(sx[hi], xe, sizeof(xe)); f[hi] = fe; } else { memcpy(sx[hi], xr, sizeof(xr)); f[hi] = fr; }
        } else if (fr < f[nh]) { memcpy(sx[hi], xr, sizeof(xr)); f[hi] = fr; }
        else {
            double xc[OF_NX];
            for (int j = 0; j < OF_NX; j++) xc[j] = c[j] + 0.5 * (sx[hi][j] - c[j]);
            double fc = of_score(xc).cost;
            if (fc < f[hi]) { memcpy(sx[hi], xc, sizeof(xc)); f[hi] = fc; }
            else for (int i = 0; i <= OF_NX; i++) if (i != lo) { for (int j = 0; j < OF_NX; j++) sx[i][j] = sx[lo][j] + 0.5 * (sx[i][j] - sx[lo][j]); f[i] = of_score(sx[i]).cost; }
        }
    }
    int lo = 0;
    for (int i = 1; i <= OF_NX; i++) if (f[i] < f[lo]) lo = i;
    memcpy(x, sx[lo], sizeof(double) * OF_NX);
    *best = f[lo];
}
/* full power from cold: time to each temperature and the plateau, on the M1 plant (power / ct at 1105 C like every all-zones run) */
static void of_full_power(const char *label, const sim_kiln_owner_params_t *p)
{
    sim_kiln_cfg_t cfg;
    if (!sim_kiln_preset_owner(p, &cfg)) return;
    for (int z = 0; z < 3; z++) cfg.zone[z].plant.heater_power_w /= (float)m1_ct_of_t(M1_T_TEST_C);
    cfg.sensor_noise_c = 0.0f;
    sim_kiln_state_t st;
    memset(&st, 0, sizeof(st));
    cfg.zone[0].plant.ambient_c = cfg.zone[0].plant.ambient_c; /* ambient is per zone, set by the preset */
    sim_kiln_reset(&st, &cfg);
    const float d[3] = {1.0f, 1.0f, 1.0f};
    static const float marks[] = {500, 800, 1000, 1100, 1200, 1250, 1300};
    double hit[7];
    for (int i = 0; i < 7; i++) hit[i] = -1.0;
    double peak = 0.0, t_peak = 0.0;
    for (int t = 0; t < 30 * 3600; t += 5) {
        for (int k = 0; k < 5; k++) sim_kiln_step(&st, &cfg, d, 1.0f);
        double r = sim_kiln_reading_c(&st, &cfg, 1);
        if (r > peak + 0.02) peak = r, t_peak = t;
        for (int i = 0; i < 7; i++) if (hit[i] < 0.0 && r >= (double)marks[i]) hit[i] = t + 5;
    }
    printf("  full power from 19 C (%s): ", label);
    for (int i = 0; i < 7; i++) { if (hit[i] >= 0.0) printf("%.0f C at %.1f h, ", (double)marks[i], hit[i] / 3600.0); else printf("%.0f C never, ", (double)marks[i]); }
    printf("plateau %.0f C (30 h run, still rising at %.1f h)\n", peak, t_peak / 3600.0);
}
static void part_ownerfit(void)
{
    printf("\n## owner_real fit: replay of the 2026-12-19 cold trace\n");
    const char *path = getenv("KILN_OWNERFIT_TRACE");
    if (!path) path = "../../../../docs/sim/data/owner_real_trace_2026-12-19.csv";
    if (getenv("KILN_OWNERFIT_SMOOTH")) of_smooth = atoi(getenv("KILN_OWNERFIT_SMOOTH"));
    if (!of_load(path)) { printf("cannot read the trace %s\n", path); TEST_CHECK(false, "ownerfit: trace readable"); return; }
    printf("trace %s: %d samples, smoothing %d, first duty (s) bottom/mid/top %.0f / %.0f / %.0f\n", path, of_n, of_smooth, (double)of_first_on[0], (double)of_first_on[1], (double)of_first_on[2]);
    {
        float col[OF_N];
        printf("trace first response (own first duty to +1 C), bottom/mid/top: ");
        for (int z = 0; z < 3; z++) { for (int i = 0; i < of_n; i++) col[i] = of_rd[i][z]; printf("%.0f ", of_first_resp(of_t_s, col, of_n, of_first_on[z])); }
        printf("s (autotune.json: 227 / 141 / 137)\n");
    }
    double x[OF_NX], step[OF_NX] = {0.3, 0.3, 0.3, 0.3, 0.08, 0.08, 0.08, 10.0, 0.4}, best = 0.0;
    sim_kiln_owner_params_t d0;
    sim_kiln_owner_params_real(&d0, SIM_OWNER_REAL_NOMINAL);
    for (int z = 0; z < 3; z++) x[z] = log((double)d0.zone_c_mult[z]), x[4 + z] = d0.bias[z];
    x[3] = d0.coupling_ratio, x[7] = d0.transport_s, x[8] = d0.tube.tube_wire_d_mm;
    of_score_t s0 = of_score(x);
    printf("start (the committed owner_real preset): cost %.3f, rms %.2f / %.2f / %.2f C\n", s0.cost, s0.rms[0], s0.rms[1], s0.rms[2]);
    if (getenv("KILN_OWNERFIT_COUPLING")) { of_fix_coupling = atof(getenv("KILN_OWNERFIT_COUPLING")); x[3] = of_fix_coupling; }
    const char *ie = getenv("KILN_OWNERFIT_ITERS");
    const int iters = ie ? atoi(ie) : 600;
    for (int rs = 0; rs < 4; rs++) {
        of_nm(x, step, iters, &best);
        for (int i = 0; i < OF_NX; i++) step[i] *= 0.5;
        if (x[3] < 0.0) x[3] = 0.0;
    }
    of_score_t s = of_score(x);
    printf("fit: cost %.4f\n  zone_c_mult bottom/mid/top %.4f / %.4f / %.4f, coupling_ratio %.4f, bias %.4f / %.4f / %.4f, transport_s %.2f, tube_wire_d_mm %.3f\n",
           best, exp(x[0]), exp(x[1]), exp(x[2]), x[3], x[4], x[5], x[6], x[7], x[8]);
    printf("  RMS (C) bottom/mid/top %.3f / %.3f / %.3f, max |err| %.3f / %.3f / %.3f, sim first response %.0f / %.0f / %.0f s (json 227 / 141 / 137)\n", s.rms[0], s.rms[1], s.rms[2],
           s.max[0], s.max[1], s.max[2], s.first[0], s.first[1], s.first[2]);
    sim_kiln_owner_params_t p;
    of_apply(x, &p);
    static float sr[OF_N][3];
    if (of_replay(&p, sr) && getenv("KILN_OWNERFIT_DUMP")) {
        printf("t_s, measured bottom/mid/top, sim bottom/mid/top (C)\n");
        for (int i = 0; i < of_n; i++) printf("%.0f, %.2f %.2f %.2f, %.2f %.2f %.2f\n", (double)of_t_s[i], (double)of_rd[i][0], (double)of_rd[i][1], (double)of_rd[i][2], (double)sr[i][0], (double)sr[i][1], (double)sr[i][2]);
    }
    if (getenv("KILN_OWNERFIT_QSWEEP")) {
        for (double q = 800.0; q <= 3200.0; q += 200.0) {
            sim_kiln_owner_params_t pq;
            sim_kiln_owner_params_real(&pq, SIM_OWNER_REAL_NOMINAL);
            pq.q_w = (float)q;
            char lab[32];
            snprintf(lab, sizeof(lab), "q_w %.0f", q);
            of_full_power(lab, &pq);
        }
    }
    for (int v = 0; v < 3; v++) {
        sim_kiln_owner_params_t pv;
        sim_kiln_owner_params_real(&pv, (sim_owner_real_t)v);
        static const char *const vn[3] = {"nominal", "fast", "slow"};
        printf("variant %s: q_w %.0f W, rad_share %.2f, c_tot %.0f J/C\n", vn[v], (double)pv.q_w, (double)pv.rad_share, (double)pv.c_tot_j_per_c);
        of_full_power(vn[v], &pv);
    }
}

/* ================================================================================================================
 * owner_real rehearsal (docs/sim/OWNER_REAL_PRESET.md): the all-zones autotune on the wizard's settings only (tube setting tau 60, no stored
 * model), then firings with the stored result. KILN_TUBE_PART=ownerreal; KILN_OWNERREAL_VARIANTS=0,1,2 (nominal, fast, slow; default all).
 * Trips are counted, not acted on (count mode, as in every part of this study): a real run would have ended at the FIRST one.
 * ================================================================================================================ */
static const char *of_ph_name(int p)
{
    static const char *const n[] = {"RAMP", "HOLD", "CLIMB", "SETTLE", "DWELL", "RELAY"};
    return (p >= 0 && p < 6) ? n[p] : "?";
}
static float s_max_ramp_env = 0.0f; /* KILN_TUBE_MAXRAMP: the wizard max ramp for the owner_real part (default 300) */
/* ONEZ-PLANT (KILN_ORACLE_RXZ=1, default off): a closed-loop oracle for a ONE-zone ok4 plant (the m1_truth oracle needs the linearisation helpers, which the ok4 plant does not have, so its gains
 * are NaN there). The plant is held at the duty u0 whose steady reading is t_test (the one relay duty on all three element groups) and driven by a continuous proportional controller
 * duty = u0 + Kc (setpoint - reading) on the thermocouple reading (tube chain included, no noise) after a +2 C setpoint step. The ultimate gain Ku is the Kc at which the reading's peak-to-peak
 * oscillation stops decaying between two 45 minute windows (bisection on log Kc); Tu is the period of that oscillation. Tyreus-Luyben: Kp = Ku / 2.2 (duty per C), Ti = 2.2 Tu. It is the
 * ultimate point of the actual plant at one operating point (a continuous duty, not the 60 s heater window), the same notion as m1_truth's. */
static double oracle_loop(const sim_kiln_cfg_t *pc, const float *d0, float u0, double kc, float sp, double *period_s)
{
    sim_kiln_state_t st;
    sim_kiln_reset(&st, pc);
    if (!sim_kiln_set_steady(&st, pc, d0)) return -1.0;
    double lo1 = 1e9, hi1 = -1e9, lo2 = 1e9, hi2 = -1e9, mean = 0.0;
    static double rd[7200];
    for (int s = 0; s < 7200; s++) {
        const double r = (double)sim_kiln_reading_c(&st, pc, 0);
        float d[3] = {(float)((double)u0 + kc * ((double)sp - r)), 0.0f, 0.0f};
        if (d[0] < 0.0f) d[0] = 0.0f;
        if (d[0] > 1.0f) d[0] = 1.0f;
        sim_kiln_step(&st, pc, d, 1.0f);
        rd[s] = (double)sim_kiln_reading_c(&st, pc, 0);
        if (s >= 1800 && s < 4500) { if (rd[s] < lo1) lo1 = rd[s]; if (rd[s] > hi1) hi1 = rd[s]; mean += rd[s] / 2700.0; }
        if (s >= 4500) { if (rd[s] < lo2) lo2 = rd[s]; if (rd[s] > hi2) hi2 = rd[s]; }
    }
    if (period_s) { /* mean spacing of the upward crossings of the late window's mean */
        double m2 = 0.0;
        for (int s = 4500; s < 7200; s++) m2 += rd[s] / 2700.0;
        int n = 0, first = -1, last = -1;
        for (int s = 4501; s < 7200; s++) if (rd[s - 1] < m2 && rd[s] >= m2) { if (first < 0) first = s; last = s; n++; }
        *period_s = n >= 2 ? (double)(last - first) / (double)(n - 1) : NAN;
    }
    (void)mean;
    const double a1 = hi1 - lo1, a2 = hi2 - lo2;
    return a1 > 1e-9 ? a2 / a1 : -1.0;
}

static bool step_oracle(const sim_kiln_cfg_t *plant, float t_test, double *kp, double *ti, double *ku_out, double *tu_out)
{
    if (!plant->ok4.on || plant->zone_count != 1) return false;
    sim_kiln_cfg_t pc = *plant;
    pc.sensor_noise_c = 0.0f;
    pc.zone[0].plant.heater_power_w /= (float)m1_ct_of_t(1105.0);
    float lo = 0.0f, hi = 1.5f, rd[3], d[3] = {0.0f, 0.0f, 0.0f};
    for (int it = 0; it < 40; it++) {
        const float m = 0.5f * (lo + hi);
        d[0] = m;
        if (!sim_kiln_steady_state(&pc, NULL, d, NULL, rd)) return false;
        if (rd[0] < t_test) lo = m; else hi = m;
    }
    const float u0 = 0.5f * (lo + hi);
    if (!(u0 > 0.0f) || u0 > 0.98f) return false;
    d[0] = u0;
    double klo = 1e-4, khi = 8.0;
    if (oracle_loop(&pc, d, u0, klo, t_test + 2.0f, NULL) >= 0.98) return false;  /* unstable already at the smallest gain */
    if (oracle_loop(&pc, d, u0, khi, t_test + 2.0f, NULL) < 0.98) return false;   /* still decaying at the largest gain */
    for (int it = 0; it < 30; it++) {
        const double km = sqrt(klo * khi);
        if (oracle_loop(&pc, d, u0, km, t_test + 2.0f, NULL) >= 0.98) khi = km; else klo = km;
    }
    double tu = NAN;
    (void)oracle_loop(&pc, d, u0, khi, t_test + 2.0f, &tu);
    if (!isfinite(tu) || !(tu > 0.0)) return false;
    *ku_out = khi, *tu_out = tu, *kp = khi / 2.2, *ti = 2.2 * tu;
    return true;
}

static void part_ownerreal(void)
{
    const char *ve = getenv("KILN_OWNERREAL_VARIANTS");
    static const char *const vn[6] = {"nominal", "fast", "slow", "ownerkiln", "ownerkiln2", "ownerkiln3"};
    printf("\n## owner_real rehearsal (wizard settings only: tube tau 60, no stored model)\n");
    if (getenv("KILN_TUBE_KILNMAX")) s_kiln_max_c = s_m1_max_temp_c = (float)atof(getenv("KILN_TUBE_KILNMAX")); /* kilnmodel round 6a (default unset = 1300): the owner device max_temp_c 1355, so the default test level is 0.7 x max = 948.5 C */
    s_max_ramp = s_max_ramp_env > 0.0f ? s_max_ramp_env : 300.0f; /* the wizard's maximum ramp rate: the all-zones autotune ramp follows it */
    if (getenv("KILN_MM")) { float lh = 1.0f, ph = 1.0f; sscanf(getenv("KILN_MM"), "%f,%f", &lh, &ph); sim_kiln_set_mismatch(lh, ph); printf("plant mismatch: loss x%.2f at 1300 C (from 900 C), power x%.2f at 1300 C\n", (double)lh, (double)ph); }
    for (int v = 0; v < (ve && strchr(ve, '5') ? 6 : (ve && strchr(ve, '4') ? 5 : (ve && strchr(ve, '3') ? 4 : 3))); v++) { /* variant 3 = ownerkiln (docs/sim/OWNERKILN_MODEL.md), 4 = ownerkiln2 (docs/sim/OWNERKILN2_MODEL.md), only when asked for */
        char key[2] = {(char)('0' + v), 0};
        if (ve && !strstr(ve, key)) continue;
        s_owner_variant = v;
        const int ocfg = getenv("KILN_OWNERREAL_CFG") ? atoi(getenv("KILN_OWNERREAL_CFG")) : 2; /* AT-HEADROOM P4-PRE (default 2 = tube, tau 60 compensation, unchanged): 0 bare tau 0, 1 tube tau 0 (uncompensated lag), 3 tube tau(T) */
        own_defaults(k_cfgs[ocfg].tc);
        printf("\n### variant %s: q_w %.0f W\n", vn[v], (double)s_own.q_w);
        run_autotune(ocfg);
        const at_out_t *a = &s_at_out[ocfg];
        printf("autotune: state %d (%s) flags 0x%05X, ended at %d s (%.2f h), T_test %.0f C, dwell %u s, peak %.0f C, reason \"%s\"\n", (int)a->o.state,
               a->o.state == AUTOTUNE_ENGINE_DONE ? "DONE" : "NOT DONE", (unsigned)a->o.flags, a->o.ticks, a->o.ticks / 3600.0, (double)a->o.t_test_c, (unsigned)a->o.dwell_s,
               (double)a->o.t_peak_c, a->o.reason);
        printf("  start estimate autotune_az_estimate_s(19, T_test, wizard max ramp) = %.2f h; actual %.2f h; est - actual %+.2f h\n", (double)autotune_az_estimate_best_case_s(s_own.ambient_c, a->o.t_test_c, s_max_ramp) / 3600.0,
               a->o.ticks / 3600.0, (double)autotune_az_estimate_best_case_s(s_own.ambient_c, a->o.t_test_c, s_max_ramp) / 3600.0 - a->o.ticks / 3600.0);
        if (!getenv("KILN_MM") && !getenv("KILN_TUBE_BIAS") && !getenv("KILN_OWNERREAL_TOP15") && !getenv("KILN_TUBE_NOISE") && !getenv("KILN_TUBE_TTEST") && !getenv("KILN_TUBE_MAXRAMP")) {   /* ATTIME 2026-12-20: the shipped settings on the fitted kilns (the knobs above move the plant, not these gates) */
            const double est_h = (double)autotune_az_estimate_best_case_s(s_own.ambient_c, a->o.t_test_c, s_max_ramp) / 3600.0, act_h = a->o.ticks / 3600.0;
            bool kept = true;
            for (int z = 0; z < s_nzs; z++) kept = kept && a->o.res[z].kind != AUTOTUNE_AZ_RES_REFUSED && isfinite(a->o.res[z].kp) && isfinite(a->o.res[z].ti_s);
            TEST_CHECK(a->o.state == AUTOTUNE_ENGINE_DONE && (a->o.flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u && kept && act_h < 11.5, "owner_real: the all-zones autotune finishes inside 11.5 h with the relay stage reached and gains kept on every zone");
            TEST_CHECK(est_h - act_h >= -0.5 && est_h - act_h <= 1.5, "owner_real: the start estimate is not short by more than 30 min nor long by more than 1.5 h");
        }
        if (getenv("KILN_ONEZONE")) printf("ONEZ run: bootstrap PI on every zone %d, zones %d, checkpoint tick %d, est at the checkpoint %.2f h\n", (int)a->o.bootstrap_ok, s_nzs, a->o.seg_cp_done, (double)a->o.est_cp_s / 3600.0); /* onezone study (default off) */
        printf("  phases:");
        for (int k = 0; k < s_phl_n; k++) printf(" %s@%.0fs", of_ph_name(s_phl[k].ph), s_phl[k].t);
        printf("; checkpoint tick %d, relay ticks %d; the engine's own estimate at the start %.1f h (cap 16 h), at the end of the run %.0f s remaining\n", a->o.seg_cp_done, a->o.relay_ticks,
               (double)a->o.est_first / 3600.0, (double)a->o.est_last_run);
        if (s_nzs == 1) printf("  first response own-relay->+1C of the one zone (the thermocouple, section %s) %.0f s (raw %.0f); k' x1e3 %.3f; max duty-pinned stretch %u s\n", a->plant.ok4.tc_node == 0 ? "bottom" : (a->plant.ok4.tc_node == 1 ? "mid" : "top"), (double)a->l_meas[0], (double)a->l_raw[0], 1e3 * (double)a->k_est[0], (unsigned)a->o.pin_run_s);
        else printf("  first responses own-relay->+1C bottom/mid/top %.0f / %.0f / %.0f s (raw %.0f / %.0f / %.0f); k' x1e3 %.3f / %.3f / %.3f; max duty-pinned stretch %u s\n", (double)a->l_meas[0], (double)a->l_meas[1],
               (double)a->l_meas[2], (double)a->l_raw[0], (double)a->l_raw[1], (double)a->l_raw[2], 1e3 * (double)a->k_est[0], 1e3 * (double)a->k_est[1], 1e3 * (double)a->k_est[2], (unsigned)a->o.pin_run_s);
        for (int z = 0; z < s_nzs; z++) {
            const az_result_t *r = &a->o.res[z];
            printf("  result zone %d (%s): kind %d flags 0x%05X K %.0f C tau %.0f s L %.0f s (ff_l %.0f, l_meas %.0f) Kp %.4f Ti %.0f s alpha %.3g beta %.3g\n", z, s_nzs == 1 ? "onezone" : (z == 0 ? "bottom" : (z == 1 ? "middle" : "top")), (int)r->kind,
                   (unsigned)r->flags, (double)r->k, (double)r->tau_s, (double)r->l_s, (double)r->ff_l_s, (double)r->l_meas_s, (double)r->kp, (double)r->ti_s, (double)r->alpha, (double)r->beta);
        }
        for (int z = 0; z < s_nzs; z++) {
            const az_result_t *r = &a->o.res[z];
            printf("  detail zone %d: kprime %.3g ku %.3g tu %.0f tan_l %.0f l_use %.0f shadow kp %.4g ti %.0f kp*span %.1f\n", z, (double)r->kprime, (double)r->ku, (double)r->tu_s, (double)r->tan_l_s, (double)r->l_use_s,
                   (double)r->shadow_kp, (double)r->shadow_ti_s, (double)r->kp * ((double)a->o.t_test_c - (double)s_own.ambient_c));
        }
        {   /* the loss model's predicted hold duty against the plant's true hold duty at 1200 and 1285 C (reading) */
            sim_kiln_cfg_t pc = a->plant;
            for (int z = 0; z < s_nzs; z++) pc.zone[z].plant.heater_power_w /= (float)m1_ct_of_t(1105.0);
            static const float tt[2] = {1200.0f, 1285.0f};
            for (int z = 0; z < s_nzs; z++) {
                const az_result_t *r = &a->o.res[z];
                printf("  hold duty zone %d:", z);
                for (int q = 0; q < 2; q++) {
                    float lo = 0.0f, hi = 1.5f, rd[3], d[3];
                    for (int it = 0; it < 30; it++) {
                        const float m = 0.5f * (lo + hi);
                        d[0] = d[1] = d[2] = m;
                        if (!sim_kiln_steady_state(&pc, NULL, d, NULL, rd)) break;
                        if (rd[z] < tt[q]) lo = m; else hi = m;
                    }
                    const float pred = (isfinite(r->alpha) && isfinite(r->beta)) ? zone_loss_u_hold(r->alpha, r->beta, s_own.ambient_c, tt[q]) : NAN;
                    printf(" %.0f C model %.3f / true %.3f;", (double)tt[q], (double)pred, (double)(0.5f * (lo + hi)));
                }
                printf("\n");
            }
        }
        printf("  guard trips during the autotune (count mode; ESP+Pico): %d\n", a->g.n_ev);
        print_trips(&a->g, 1e18);
        {   /* kilnmodel round 5b: the stored result of THIS plant and bracket as sim_realexec input (RXPLANT / RXZ, same fields as the rehearse part prints), so a firing row uses gains of its own plant */
            sfe_zone_t gz[SFE_MAX_ZONES];
            bool gfz = false;
            const bool gok = zones_from_at(a, gz, &gfz);
            if (s_nzs == 1) printf("RXGAINS %s kinds %d\n", gok ? "ok" : "none (a result was withheld or has no gains)", (int)a->o.res[0].kind);
            else printf("RXGAINS %s kinds %d/%d/%d\n", gok ? "ok" : "none (a result was withheld or has no gains)", (int)a->o.res[0].kind, (int)a->o.res[s_nzs > 1 ? 1 : 0].kind, (int)a->o.res[s_nzs > 2 ? 2 : 0].kind);
            if (gok) {
                printf("RXPLANT variant %d ctot %s ct %d maxramp %.0f\n", v, getenv("KILN_TUBE_CTOT") ? getenv("KILN_TUBE_CTOT") : "22000", getenv("KILN_TUBE_CT") ? 1 : 0, (double)s_max_ramp);
                for (int zq = 0; zq < s_nzs; zq++) {
                    const sfe_zone_t *q = &gz[zq];
                    const zone_cfg_t *f = &s_fz[zq];
                    printf("RXZ %d kp %.9g ki %.9g kd %.9g dtau %.9g b %.9g range %.9g derive %d ffon %d k %.9g tau %.9g dead %.9g fzon %d fit_t %.9g fit_a %.9g lsrc %d alpha %.9g beta %.9g tamb %.9g tlo %.9g thi %.9g\n", zq, (double)q->pid.kp, (double)q->pid.ki,
                           (double)q->pid.kd, (double)q->pid.d_filter_tau_s, (double)q->pid.b, (double)q->pid.pid_range_c, (int)q->derive_range, (int)q->ff_enabled, (double)q->ff_k_dc, (double)q->ff_tau_s, (double)q->ff_dead_time_s, (int)gfz,
                           (double)f->model_fit_temp_c, (double)f->model_fit_ambient_c, (int)f->loss_source, (double)f->loss_alpha, (double)f->loss_beta, (double)f->loss_t_amb_c, (double)f->loss_t_lo_c, (double)f->loss_t_hi_c);
                }
            }
        }
        if (getenv("KILN_ORACLE_RXZ")) { /* ONEZ-PLANT rows (default off): oracle gains for a firing */
            double okp = NAN, oti = NAN, oku = NAN, otu = NAN;
            const bool have = step_oracle(&a->plant, a->o.t_test_c, &okp, &oti, &oku, &otu);
            printf("RXORACLE 0 kp %.9g ti %.9g t_test %.1f Ku %.5g Tu %.0f (%s)\n", okp, oti, (double)a->o.t_test_c, oku, otu, have ? "closed-loop oracle: the ultimate point of the plant at the T_test operating point, Tyreus-Luyben" : "none: not a one-zone ok4 plant or no ultimate point found");
        }
        if (getenv("KILN_G1AT_ATONLY")) continue; /* G1AT study (default off): the autotune only, no firing rehearsal */
        if (a->o.state != AUTOTUNE_ENGINE_DONE) { printf("  autotune did not complete: no firing rehearsal for this variant\n"); continue; }
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        if (!gains_for(2, z, &fz_on)) { printf("  no accepted gains\n"); continue; }
        printf("\n| firing | arm | peak C | finished | end of hold (h) | trips (count mode) | first trip | peak S bot/mid/top (C) | cone S bot/mid/top | cone meas bot/mid/top | cone @C bot/mid/top | max spread (C) | peak S - target (C) |\n|---|---|---|---|---|---|---|---|---|---|---|---|---|\n");
        if (getenv("KILN_G4_BRTF6")) { /* g4drift row 2: the catalogue profile BRTF6 (316 C/h to 1083 C, 111 C/h to 1222 C, hold 0) with these autotune gains and the weak release (KILN_SFE_WZR=1) */
            const sfe_seg_t seg[2] = {{316.0f, 1083.0f, 0.0f}, {111.0f, 1222.0f, 0.0f}};
            fire_out_t o;
            s_dwell1s_seg = 1;
            firing(&k_cfgs[2], z, fz_on, seg, 2, NULL, 0.0, cone_index("6"), 60.0, &o);
            s_dwell1s_seg = -1;
            char sh[200];
            trip_summary(&o.g, -1.0, 1e18, sh, sizeof(sh));
            printf("BRTF6 %s: finished %s end %.2f h trips %s\n", vn[v], o.cone_ok ? "yes" : "NO", o.t_end / 3600.0, sh);
            print_trips(&o.g, 1e18);
            TEST_CHECK(o.g.esp_by[THERMAL_GUARD_TRIP_DRIFT] == 0, "g4below: BRTF6 on the slow owner_real kiln (KILN_G4_BRTF6=1, KILN_SFE_WZR=1): a healthy weakest zone at the duty rail climbing slower than planned gets no guard 4 trip");
            continue;
        }
        static const char *const an[2] = {"hold 0, ramps only", "hold 10, designed peak"};
        for (int fi = 0; fi < 3; fi++) {
            for (int arm = getenv("KILN_OWNERREAL_ARM1ONLY") ? 1 : 0; arm < 2; arm++) {
                sfe_seg_t seg[6];
                int ns = 0;
                float pk = 0.0f;
                const char *label = fi == 0 ? "04" : (fi == 1 ? "6" : "10");
                const char *name = fi == 0 ? "bisque cone 04 (60 C/h to 90, 1 h, 150 C/h)" : (fi == 1 ? "glaze cone 6 (150 C/h)" : "cone 10 (80 C/h to 120, 1 h, 100 C/h)");
                if (fi == 0) {
                    pk = arm ? (float)design_peak(cone_index("04"), 10.0) : cone_c("04");
                    seg[ns++] = (sfe_seg_t){60.0f, 90.0f, 3600.0f};
                    if (arm) { seg[ns++] = (sfe_seg_t){150.0f, pk - 100.0f, 0.0f}; seg[ns++] = (sfe_seg_t){60.0f, pk, 600.0f}; }
                    else seg[ns++] = (sfe_seg_t){150.0f, pk, 0.0f};
                } else {
                    ns = sched_cone(label, fi == 2, fi == 2 ? 100.0f : 150.0f, arm, &pk, seg);
                }
                fire_out_t o;
                s_witness_seg = arm ? ns - 1 : -1;
                firing(&k_cfgs[2], z, fz_on, seg, ns, NULL, 0.0, cone_index(label), 60.0, &o);
                s_witness_seg = -1;
                char first[120] = "-", sh[200];
                if (o.g.n_ev) snprintf(first, sizeof(first), "%.2f h %s z%d", o.g.ev[0].t / 3600.0, o.g.ev[0].pico ? pico_reason_name(o.g.ev[0].reason) : esp_reason_name(o.g.ev[0].reason), o.g.ev[0].zone);
                trip_summary(&o.g, -1.0, 1e18, sh, sizeof(sh));
                printf("| %s | %s | %.0f | %s | %.2f | %s | %s | %.0f / %.0f / %.0f | %+.2f / %+.2f / %+.2f | %+.2f / %+.2f / %+.2f | %+.2f / %+.2f / %+.2f | %.0f | %+.1f |\n", name, an[arm], (double)pk, o.cone_ok ? "yes" : "NO",
                       o.t_end / 3600.0, sh, first, (double)o.s_peak_z[0], (double)o.s_peak_z[1], (double)o.s_peak_z[2], o.cone_end[0][0], o.cone_end[0][1], o.cone_end[0][2], o.cone_end[1][0], o.cone_end[1][1],
                       o.cone_end[1][2], o.cone_end[2][0], o.cone_end[2][1], o.cone_end[2][2], (double)o.spread_max_c, (double)(fmaxf(o.s_peak_z[0], fmaxf(o.s_peak_z[1], o.s_peak_z[2])) - pk));
                if (getenv("KILN_ONEZONE")) printf("ONEZ %s | %s | hold_over_true %.1f C hold_over_reading %.1f C mean60_over %.1f C ripple_p2p %.1f C n_holds %d t_end %.2f h\n", label, an[arm], (double)o.hold_over_true[0], (double)o.hold_over[0], (double)o.s_mean60_over, (double)o.s_ripple_p2p, o.n_holds, o.t_end / 3600.0); /* onezone study (default off) */
                print_trips(&o.g, 1e18);
            }
        }
    }
    s_owner_variant = -1;
}

/* ================================================================================================================
 * rxcmp (docs/sim/REALEXEC_HARNESS.md): the same rows as sim_realexec.c on THIS (hand-mirror) harness, fixed gains, no feedforward model.
 * KILN_TUBE_PART=rxcmp; RX_KP, RX_TI_S = the gains (defaults 0.02 per C, 900 s, d filter 30 s, range 25 C = what the real executor reports).
 * Switches set as the firmware does as far as the harness goes: ramp_assist, dwell_lock, weak release ON, 1 s dwell phase on a hold-0 peak, the
 * witness segment on the hold-10 rows. Trips are counted, not acted on (count mode): the first one is where the real run would have ended.
 * ================================================================================================================ */
static void rxcmp_row(const char *id, int variant, int fault)
{
    float kp = getenv("RX_KP") ? (float)atof(getenv("RX_KP")) : 0.02f, ti = getenv("RX_TI_S") ? (float)atof(getenv("RX_TI_S")) : 900.0f;
    sfe_zone_t z[SFE_MAX_ZONES];
    sfe_cfg_t d;
    sfe_cfg_default(&d);
    for (int i = 0; i < NZ; i++) {
        z[i] = d.zone[i];
        z[i].pid = (pid_cfg_t){.kp = kp, .ki = kp / ti, .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f, .pid_range_c = 25.0f};
        z[i].ff_enabled = false, z[i].derive_range = false;
    }
    sfe_seg_t seg[6];
    int ns = 0;
    float pk = 0.0f;
    bool h10 = !strcmp(id, "c6h10") || !strcmp(id, "dead600") || !strcmp(id, "tcstep600");
    if (!strncmp(id, "brtf6", 5)) {
        seg[0] = (sfe_seg_t){316.0f, 1083.0f, 0.0f}, seg[1] = (sfe_seg_t){111.0f, 1222.0f, 0.0f}, ns = 2, pk = 1222.0f;
    } else {
        ns = sched_cone("6", false, 150.0f, h10 ? 1 : 0, &pk, seg);
    }
    s_owner_variant = variant;
    s_wt_wzr = true;
    s_witness_seg = (h10 && getenv("RX_WITNESS")) ? ns - 1 : -1; /* default off, as the firmware: the witness is set up only by the live page POST (profiles_live_witness_http.c:515), never by a plain start; RX_WITNESS=1 turns it on in both harnesses */
    s_dwell1s_seg = (seg[ns - 1].hold_s <= 0.0f) ? ns - 1 : -1;
    fault_spec_t fs;
    memset(&fs, 0, sizeof(fs));
    if (fault == 1) fs = (fault_spec_t){F_DEAD, 2, 600.0f, false, false, 0.0f};
    if (fault == 2) fs = (fault_spec_t){F_TCD, 2, 600.0f, false, false, 0.0f, TCD_STEP, 200.0f, 0, 0x4, 60.0f};
    fire_out_t *o = (fire_out_t *)malloc(sizeof(*o));
    const int ci = cone_index("6");
    clock_t c0 = clock();
    firing(&k_cfgs[2], z, false, seg, ns, fault ? &fs : NULL, fault ? 3600.0 : 0.0, fault ? -1 : ci, 60.0, o);
    const double wall = (double)(clock() - c0) / CLOCKS_PER_SEC;
    printf("\nMIRROR ROW %s | variant %d | gains kp %.4f ti %.0f s | end of run %.0f s = %.3f h | cone_ok %d | wall %.1f s\n", id, variant, (double)kp, (double)ti, o->t_end > 0.0 ? o->t_end : o->t_run_end,
           (o->t_end > 0.0 ? o->t_end : o->t_run_end) / 3600.0, (int)o->cone_ok, wall);
    printf("RESULT %s hours %.3f peakS %.0f %.0f %.0f cone_end %+.2f %+.2f %+.2f trips(esp+pico, count mode) %d\n", id, (o->t_end > 0.0 ? o->t_end : o->t_run_end) / 3600.0, (double)o->s_peak_z[0], (double)o->s_peak_z[1], (double)o->s_peak_z[2],
           o->cone_end[0][0], o->cone_end[0][1], o->cone_end[0][2], o->g.n_ev);
    if (fault) printf("MIRROR FAULT injected %d at %.0f s; first trip after it: %s\n", (int)o->injected, o->inj_t, o->tripped ? "yes" : "none");
    for (int k = 0; k < o->g.n_ev && k < 12; k++)
        printf("TRIP %s t=%.0f s (%.3f h) zone %d %s %s: %s\n", id, o->g.ev[k].t, o->g.ev[k].t / 3600.0, o->g.ev[k].zone, o->g.ev[k].pico ? "pico" : "esp",
               o->g.ev[k].pico ? pico_reason_name(o->g.ev[k].reason) : esp_reason_name(o->g.ev[k].reason), o->g.ev[k].detail);
    free(o);
    s_wt_wzr = false, s_witness_seg = -1, s_dwell1s_seg = -1, s_owner_variant = -1;
}
static void part_rxcmp(void)
{
    const char *only = getenv("RX_ROW");
    static const struct { const char *id; int variant; int fault; } rows[] = {
        {"c6h10", 0, 0}, {"c6h0", 0, 0}, {"brtf6slow", 2, 0}, {"brtf6nom", 0, 0}, {"dead600", 0, 1}, {"tcstep600", 0, 2}};
    printf("\n## rxcmp: the real-executor rows on the hand-mirror harness\n");
    for (size_t k = 0; k < sizeof(rows) / sizeof(rows[0]); k++)
        if (!only || !strcmp(only, "all") || !strcmp(only, rows[k].id)) rxcmp_row(rows[k].id, rows[k].variant, rows[k].fault);
}

static void part_stockest(void)
{
    static const char *const names[] = {"small_tau60", "size_3h_3z", "size_6h_3z"};
    printf("\n## start estimate against the actual run, stock presets (bare TC, tau 0)\n");
    s_max_ramp = 300.0f;
    for (int i = 0; i < 3; i++) {
        s_stock_name = names[i];
        run_autotune(0);
        const at_out_t *a = &s_at_out[0];
        const double est = (double)autotune_az_estimate_best_case_s(s_amb_c, a->o.t_test_c, 300.0f) / 3600.0;
        printf("STOCK %s: state %d flags 0x%X T_test %.0f est %.2f h actual %.2f h est-actual %+.2f h %s\n", names[i], (int)a->o.state, (unsigned)a->o.flags, (double)a->o.t_test_c, est,
               a->o.ticks / 3600.0, est - a->o.ticks / 3600.0, a->o.reason);
        {   /* ATTIME 2026-12-20: the start estimate against the run; the tau-6 h kiln is judged by the estimate re-made at its checkpoint */
            const double act_h = a->o.ticks / 3600.0;
            if (i < 2) {
                TEST_CHECK(a->o.state == AUTOTUNE_ENGINE_DONE && (a->o.flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u && est - act_h >= -0.5 && est - act_h <= 1.5,
                           "stock presets small_tau60 and size_3h_3z: the run reaches the relay and the start estimate is within -30 min / +1.5 h");
            } else {
                const double pred_h = ((double)a->o.seg_cp_done + (double)a->o.est_cp_s) / 3600.0; /* elapsed at the checkpoint + the estimate re-made there */
                TEST_CHECK(pred_h >= act_h - 0.5 && pred_h <= act_h + 3.0 && pred_h >= 14.0,
                           "size_6h_3z: the estimate re-made at the checkpoint from the measured time constant is not short of the run (14.5 h, no dwell) by more than 30 min");
            }
        }
        {   /* ATTIME review: the live estimate counts the settle down (a mutation that leaves it frozen drops 0 over the settle) */
            const double drop = (double)a->o.est_settle_first - (double)a->o.est_settle_last;
            printf("  settle: %d ticks, estimate %.0f -> %.0f s (drop %.0f s)\n", a->o.settle_ticks, (double)a->o.est_settle_first, (double)a->o.est_settle_last, drop);
            if (a->o.settle_ticks >= 600) {
                const double want = 0.7 * (a->o.settle_ticks < 1200 ? (double)a->o.settle_ticks : 1200.0);
                TEST_CHECK(drop >= want, "the live estimate counts the settle down: its drop over the settle is at least 0.7 x min(settle, 1200 s)");
            }
        }
        printf("  phases:");
        for (int k = 0; k < s_phl_n; k++) printf(" %s@%.0fs", of_ph_name(s_phl[k].ph), s_phl[k].t);
        printf("; relay ticks %d, checkpoint tick %d, tau_climb %.0f s, est at start %.2f h, est at end %.0f s\n", a->o.relay_ticks, a->o.seg_cp_done, (double)a->o.tau_climb_s, (double)a->o.est_first / 3600.0, (double)a->o.est_last_run);
    }
    s_stock_name = NULL;
}

/* ===== frozentc Phase 1 (docs/sim/FROZENTC_STUDY.md): one candidate setting per run (KILN_FTC_P / KILN_FTC_SHADOW, ftc_study.h); KILN_FTC_ROWS = faults,healthy,stick,half (comma list) ===== */
static void ftc_stat_cols(const fire_out_t *o, int fz)
{
    const ftc_zone_t *zs = &s_ftc[fz];
    printf(" %d / %d | %.0f |", zs->probes_pre, zs->probes_post, zs->first_probe_post_t >= 0.0 ? zs->first_probe_post_t - o->inj_t : -1.0);
    if (!s_ftc_shadow) { printf(" - | - |"); return; }
    printf(" nq %d, def max %.1f, fire(10/20/40):", zs->nq, (double)zs->m_def_max);
    for (int k = 0; k < FTC_NTH; k++) { if (zs->m_fire_t[k] >= 0.0) printf(" %s%.0f@%.0fC", zs->m_fire_pre[k] ? "PRE " : "+", zs->m_fire_t[k] - (zs->m_fire_pre[k] ? 0.0 : o->inj_t), (double)zs->m_fire_true[k]); else printf(" -"); }
    printf(" | rn %d, corr min %.2f, fire(.25/.40):", zs->r_n, (double)zs->r_corr_min);
    for (int k = 0; k < 2; k++) { if (zs->r_fire_t[k] >= 0.0) printf(" %s%.0f@%.0fC", zs->r_fire_pre[k] ? "PRE " : "+", zs->r_fire_t[k] - (zs->r_fire_pre[k] ? 0.0 : o->inj_t), (double)zs->r_fire_true[k]); else printf(" -"); }
    printf(" |");
}
/* frozentc: KILN_FTC_GAINS=boot = a wizard-only kiln: the owner's placeholder PID (kp 0.0371, ki 0.0001), no stored model (no feedforward, nothing for guard 3 / M) */
static bool ftc_gains(int ci, sfe_zone_t z[SFE_MAX_ZONES], bool *fz_on)
{
    if (!gains_for(ci, z, fz_on)) return false;
    const char *e = getenv("KILN_FTC_GAINS");
    if (e && (!strcmp(e, "half") || !strcmp(e, "double"))) {
        const float f = !strcmp(e, "half") ? 0.5f : 2.0f;
        for (int i = 0; i < NZ; i++) z[i].pid.kp *= f, z[i].pid.ki *= f, z[i].pid.kd *= f;
    }
    if (getenv("KILN_FTC_ATTR")) {
        printf("GAINS | %s | %s |", k_cfgs[ci].name, e ? e : "accepted");
        for (int i = 0; i < NZ; i++) printf(" z%d Kp %.4f Ti %.0f s", i, (double)z[i].pid.kp, z[i].pid.ki > 0.0f ? (double)(z[i].pid.kp / z[i].pid.ki) : 0.0);
        printf("\n");
    }
    if (e && !strcmp(e, "boot")) {
        for (int i = 0; i < NZ; i++) {
            sfe_bootstrap_zone(1300.0f, &z[i]);
            z[i].pid.kp = 0.0371f, z[i].pid.ki = 0.0001f, z[i].ff_enabled = false;
        }
        *fz_on = false;
    }
    return true;
}
/* Window pins (the 600 s climbing-window floor for a declared tube with no stored model, thermal_guard_climb_window_floor_s): the owner's real heating rate
 * (c_tot 66000) with the wizard's placeholder PID and no model, tube plant. Delays are seconds after the injection, as the frozentc table prints them. */
static void tf_setenv(const char *k, const char *v)
{
#ifdef _WIN32
    _putenv_s(k, v ? v : "");
#else
    if (v) setenv(k, v, 1); else unsetenv(k);
#endif
}
static void part_tubefloor_pins(void)
{
    printf("\n## tube floor pins (placeholder PID, real rate, tube tau(T) plant, 600 s climbing-window floor)\n");
    const char *old_ctot = getenv("KILN_TUBE_CTOT"), *old_gains = getenv("KILN_FTC_GAINS");
    tf_setenv("KILN_TUBE_CTOT", "66000");
    tf_setenv("KILN_FTC_GAINS", "boot");
    const int ci = 3;
    if (cfg_on(ci) && s_at_out[ci].ran) {
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        static fire_out_t o;
        if (ftc_gains(ci, z, &fz_on)) {
            sfe_seg_t seg[6];
            int ns = sched_build(false, 150.0f, 1200.0f, 3600.0f, 500.0, seg);
            s_dwell1s_seg = s_witness_seg = -1;
            firing(&k_cfgs[ci], z, fz_on, seg, ns, NULL, 0.0, -1, 60.0, &o);
            printf("tube floor pin: placeholder PID plain 1200 hold 1 h: %d false trip events\n", o.g.n_ev);
            TEST_CHECK(o.g.n_ev == 0, "pin: a tubed kiln on the placeholder PID (no model), plain 1200 C / 1 h: no guard trip at all (7 guard 1 false trips with the 300 s window)");
            static const struct { fault_t f; float at_c; bool at_peak; const char *name; double want; } rows[] = {
                {F_DEAD, 600.0f, false, "dead element 600 C", 573.0}, {F_K4_OPEN, 600.0f, false, "K4 open 600 C", 557.0}, {F_TC_FROZEN_NOISY, 1150.0f, false, "noisy frozen 1150 C", 701.0},
                {F_DEAD, 0.0f, true, "dead element 1200 C hold", 631.0}, {F_HALF, 0.0f, true, "half power 1200 C hold", 631.0},
            };
            ns = sched_build(false, 150.0f, 1200.0f, 3600.0f, 500.0, seg);
            for (size_t k = 0; k < sizeof(rows) / sizeof(rows[0]); k++) {
                fault_spec_t fs = {rows[k].f, 0, rows[k].at_c, rows[k].at_peak, false, 0.0f};
                firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 600.0, -1, 60.0, &o);
                printf("tube floor pin: %s: tripped %d, pico %d, delay %.0f s (want %.0f), false trips %d\n", rows[k].name, o.tripped, o.trip_pico, o.trip_t, rows[k].want, o.false_trips);
                TEST_CHECK(o.injected && o.tripped && !o.trip_pico && o.false_trips == 0 && fabs(o.trip_t - rows[k].want) <= 30.0, rows[k].name);
            }
        }
    }
    /* bare thermocouple, same placeholder PID: unchanged, the 300 s window (a bare zone gets no tube floor) */
    if (cfg_on(0) && s_at_out[0].ran) {
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        static fire_out_t ob;
        if (ftc_gains(0, z, &fz_on)) {
            sfe_seg_t seg[6];
            const int ns = sched_build(false, 150.0f, 1200.0f, 3600.0f, 500.0, seg);
            static const struct { fault_t f; float at_c; bool at_peak; const char *name; double want; } brows[] = {
                {F_DEAD, 600.0f, false, "bare placeholder PID: dead element 600 C (300 s window, no tube floor)", 310.0},
                {F_DEAD, 0.0f, true, "bare placeholder PID: dead element 1200 C hold (300 s window, no tube floor)", 314.0},
            };
            for (size_t k = 0; k < sizeof(brows) / sizeof(brows[0]); k++) {
                fault_spec_t fs = {brows[k].f, 0, brows[k].at_c, brows[k].at_peak, false, 0.0f};
                firing(&k_cfgs[0], z, fz_on, seg, ns, &fs, 600.0, -1, 60.0, &ob);
                printf("tube floor pin: %s: delay %.0f s (want %.0f)\n", brows[k].name, ob.trip_t, brows[k].want);
                TEST_CHECK(ob.injected && ob.tripped && !ob.trip_pico && fabs(ob.trip_t - brows[k].want) <= 30.0, brows[k].name);
            }
        }
    }
    tf_setenv("KILN_TUBE_CTOT", old_ctot);
    tf_setenv("KILN_FTC_GAINS", old_gains);
}
static void part_frozentc_faults(void)
{
    printf("\n## frozentc faults: P=%d X=%.0f N=%d Y=%.0f PDUR=%.0f shadow=%d (real rate: %s)\n", s_ftc_p, (double)s_ftc_x, s_ftc_n, (double)s_ftc_y, (double)s_ftc_pdur, s_ftc_shadow, getenv("KILN_TUBE_CTOT") ? "yes" : "no");
    printf("\n| config | row | detected by | delay (s) | true field at trip (C) | reading at trip | false trips | probes pre/post (fault zone) | first probe after inj (s) | M | R |\n|---|---|---|---|---|---|---|---|---|---|---|\n");
    static const struct { fault_t f; float at_c; bool at_peak; const char *name; } rows[] = {
        {F_TC_FROZEN_NOISY, 300.0f, false, "noisy frozen 300 C ramp"}, {F_TC_FROZEN_NOISY, 0.0f, true, "noisy frozen 1200 C hold"}, {F_TC_FROZEN_NOISY, 1150.0f, false, "noisy frozen 1150 C"},
        {F_TC_FROZEN, 300.0f, false, "exact frozen 300 C ramp"}, {F_TC_FROZEN, 0.0f, true, "exact frozen 1200 C hold"}, {F_TC_FROZEN, 1150.0f, false, "exact frozen 1150 C"},
        {F_DEAD, 600.0f, false, "dead element 600 C"}, {F_K4_OPEN, 600.0f, false, "K4 open 600 C"}, {F_TC_OUT, 600.0f, false, "TC detached 600 C"}, {F_TC_SHORT, 600.0f, false, "TC short 600 C"},
        {F_TC_FROZEN_NOISY, 100.0f, false, "noisy frozen 100 C"}, {F_TC_FROZEN_NOISY, 250.0f, false, "noisy frozen 250 C"},
        {F_DEAD, 0.0f, true, "dead element 1200 C hold"}, {F_K4_OPEN, 0.0f, true, "K4 open 1200 C hold"}, {F_HALF, 0.0f, true, "half power 1200 C hold"},
    };
    static fire_out_t o;
    for (int ci = 0; ci < NCFG; ci++) {
        if (ci != 0 && ci != 3) continue;
        if (!cfg_on(ci) || !s_at_out[ci].ran) continue;
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        if (!ftc_gains(ci, z, &fz_on)) continue;
        sfe_seg_t seg[6];
        const int ns = sched_build(false, 150.0f, 1200.0f, 3600.0f, 500.0, seg);
        for (size_t k = 0; k < sizeof(rows) / sizeof(rows[0]); k++) {
            const char *only = getenv("KILN_FTC_ONLY");
            if (only && !strstr(rows[k].name, only)) continue;
            if (!getenv("KILN_FTC_ATTR") && k >= 10) continue; /* the extra rows are for the attribution and shadow-statistic runs */
            fault_spec_t fs = {rows[k].f, 0, rows[k].at_c, rows[k].at_peak, false, 0.0f};
            firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 600.0, -1, 60.0, &o);
            if (!o.injected) { printf("| %s | %s | (not injected) |\n", k_cfgs[ci].name, rows[k].name); fflush(stdout); continue; }
            if (!o.tripped) printf("| %s | %s | NOT DETECTED (max true %.0f) | - | - | - | %d |", k_cfgs[ci].name, rows[k].name, (double)o.s_max, o.false_trips);
            else printf("| %s | %s | %s%s z%d | %.0f | %.0f | %.0f | %d |", k_cfgs[ci].name, rows[k].name, o.trip_pico ? "PICO " : "ESP ", o.trip_pico ? pico_reason_name(o.trip_reason) : esp_reason_name(o.trip_reason), o.trip_zone, o.trip_t, (double)o.s_at_trip, (double)o.rd_at_trip, o.false_trips);
            ftc_stat_cols(&o, 0);
            printf("\n");
            if (o.tripped && getenv("KILN_FTC_ATTR")) { /* window-average duty of the tripping zone over the last 300 / 900 s before the trip, and its duty at the last tick */
                const int tz = o.trip_zone >= 0 && o.trip_zone < NZ ? o.trip_zone : 0, tt = (int)(o.inj_t + o.trip_t);
                printf("TRIPDUTY | %s | %s | z%d | mean duty 300 s %.3f 900 s %.3f | last tick %.3f\n", k_cfgs[ci].name, rows[k].name, tz, tt >= 300 ? (double)ftc_mean(s_h_duty[tz], tt - 300, tt) : 0.0, tt >= 900 ? (double)ftc_mean(s_h_duty[tz], tt - 900, tt) : 0.0, tt >= 1 ? (double)s_h_duty[tz][tt - 1] : 0.0);
            }
            if (getenv("KILN_FTC_SHADOW_STATS") && o.injected) { ftc_dstat(rows[k].name, k_cfgs[ci].name, o.inj_t, o.tripped ? o.inj_t + o.trip_t : -1.0, 0); ftc_fstat(rows[k].name, k_cfgs[ci].name, o.inj_t, o.tripped ? o.inj_t + o.trip_t : -1.0, 0); }
            fflush(stdout);
        }
    }
}
static void part_frozentc_stick(void)
{
    printf("\n## frozentc 10 s stick (zone 0 reading frozen with noise for 10 s at 300 C and at 700 C, then recovers): P=%d shadow=%d\n", s_ftc_p, s_ftc_shadow);
    printf("\n| config | at | trips (any) | probes pre/post | first probe | M | R |\n|---|---|---|---|---|---|---|\n");
    static fire_out_t o;
    for (int ci = 0; ci < NCFG; ci++) {
        if (ci != 3) continue;
        if (!cfg_on(ci) || !s_at_out[ci].ran) continue;
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        if (!ftc_gains(ci, z, &fz_on)) continue;
        sfe_seg_t seg[6];
        const int ns = sched_build(false, 150.0f, 1000.0f, 600.0f, 0.0, seg);
        static const float at[] = {300.0f, 700.0f};
        for (int a = 0; a < 2; a++) {
            fault_spec_t fs = {F_TC_STICK10, 0, at[a], false, false, 0.0f};
            firing(&k_cfgs[ci], z, fz_on, seg, ns, &fs, 0.0, -1, 60.0, &o);
            char first[64] = "-";
            if (o.g.n_ev) snprintf(first, sizeof(first), "%.0f s %s", o.g.ev[0].t, o.g.ev[0].pico ? pico_reason_name(o.g.ev[0].reason) : esp_reason_name(o.g.ev[0].reason));
            printf("| %s | %.0f C | %d (%s) |", k_cfgs[ci].name, (double)at[a], o.g.n_ev, first);
            ftc_stat_cols(&o, 0);
            printf("\n");
            fflush(stdout);
        }
    }
}
static void part_frozentc_healthy(void)
{
    printf("\n## frozentc healthy rows: P=%d X=%.0f N=%d Y=%.0f PDUR=%.0f shadow=%d (real rate: %s)\n", s_ftc_p, (double)s_ftc_x, s_ftc_n, (double)s_ftc_y, (double)s_ftc_pdur, s_ftc_shadow, getenv("KILN_TUBE_CTOT") ? "yes" : "no");
    printf("\nHROW columns: label | cfg | ok | trips | probes (z0/z1/z2) | cone S end z0 z1 z2 | cone tail S z0 | run end (s) | max true S any | S60 over | M def max z0/z1/z2 | R corr min z0/z1/z2 | nq z0/z1/z2\n");
    static const struct { const char *name; const char *cone; bool candle; float rate; int arm; } rows[] = {
        {"plain 1200 hold 1h", NULL, false, 150.0f, 0}, {"cone 6 hold 0", "6", false, 150.0f, 0}, {"cone 6 hold 10", "6", false, 150.0f, 1},
        {"cone 10 hold 0", "10", true, 100.0f, 0}, {"cone 10 hold 10", "10", true, 100.0f, 1},
        {"plain 1200 hold 6h", NULL, false, 150.0f, 0},
    };
    static fire_out_t o;
    for (int ci = 0; ci < NCFG; ci++) {
        if (ci != 0 && ci != 3) continue;
        if (!cfg_on(ci) || !s_at_out[ci].ran) continue;
        sfe_zone_t z[SFE_MAX_ZONES];
        bool fz_on;
        if (!ftc_gains(ci, z, &fz_on)) continue;
        for (size_t k = 0; k < sizeof(rows) / sizeof(rows[0]); k++) {
            const char *only = getenv("KILN_FTC_ONLY");
            if (only && !strstr(rows[k].name, only)) continue;
            sfe_seg_t seg[6];
            int ns;
            int cone_idx = -1;
            s_dwell1s_seg = s_witness_seg = -1;
            if (!getenv("KILN_FTC_SHADOW_STATS") && k == 5) continue;
            if (!rows[k].cone) ns = sched_build(false, 150.0f, 1200.0f, k == 5 ? 21600.0f : 3600.0f, 500.0, seg);
            else { float pk; ns = sched_cone(rows[k].cone, rows[k].candle, rows[k].rate, rows[k].arm, &pk, seg); cone_idx = cone_index(rows[k].cone); if (rows[k].arm == 1) s_witness_seg = ns - 1; }
            firing(&k_cfgs[ci], z, fz_on, seg, ns, NULL, 0.0, cone_idx, 60.0, &o);
            s_witness_seg = -1;
            printf("HROW | %s | %s | %s | %d | %d/%d/%d | %+.3f %+.3f %+.3f | %+.3f | %.0f | %.0f | %+.1f | %.1f/%.1f/%.1f | %.2f/%.2f/%.2f | %d/%d/%d |\n", rows[k].name, k_cfgs[ci].name, o.cone_ok ? "cone" : "nocone", o.g.n_ev,
                   s_ftc[0].probes_pre, s_ftc[1].probes_pre, s_ftc[2].probes_pre, o.cone_end[0][0], o.cone_end[0][1], o.cone_end[0][2], o.cone_tail[0][0], o.t_run_end, (double)o.s_max_any, (double)o.s_mean60_over,
                   (double)s_ftc[0].m_def_max, (double)s_ftc[1].m_def_max, (double)s_ftc[2].m_def_max, (double)s_ftc[0].r_corr_min, (double)s_ftc[1].r_corr_min, (double)s_ftc[2].r_corr_min, s_ftc[0].nq, s_ftc[1].nq, s_ftc[2].nq);
            if (o.g.n_ev) print_trips(&o.g, 1e18);
            if (getenv("KILN_FTC_ATTR")) for (int e = 0; e < o.g.n_ev && e < 64; e++) {
                const int tz = o.g.ev[e].zone >= 0 && o.g.ev[e].zone < NZ ? o.g.ev[e].zone : 0, tt = (int)o.g.ev[e].t;
                printf("TRIPDUTY | %s | %s | trip %d at %d s z%d | mean duty 300 s %.3f 900 s %.3f | last tick %.3f\n", k_cfgs[ci].name, rows[k].name, e + 1, tt, tz, tt >= 300 ? (double)ftc_mean(s_h_duty[tz], tt - 300, tt) : 0.0, tt >= 900 ? (double)ftc_mean(s_h_duty[tz], tt - 900, tt) : 0.0, tt >= 1 ? (double)s_h_duty[tz][tt - 1] : 0.0);
            }
            if (getenv("KILN_FTC_SHADOW_STATS")) { ftc_dstat(rows[k].name, k_cfgs[ci].name, 1e9, -1.0, -1); ftc_fstat(rows[k].name, k_cfgs[ci].name, 1e9, -1.0, -1); }
            fflush(stdout);
        }
    }
}
static void part_frozentc_half(void)
{
    printf("\n## frozentc half-power rows (presets, bootstrap gains): P=%d X=%.0f N=%d Y=%.0f\n\n| preset | where | tripped by (delay s) | true max | probes pre/post z0 |\n|---|---|---|---|---|\n", s_ftc_p, (double)s_ftc_x, s_ftc_n, (double)s_ftc_y);
    static const char *const pn[] = {"small_tau30", "size_90min_3z", "size_3h_3z"};
    static const struct { bool at_peak; float at_c; const char *name; } where[] = {{false, 300.0f, "300 C ramp"}, {true, 0.0f, "hold"}};
    sfe_seg_t seg[6];
    const int ns = sched_build(false, 150.0f, 1000.0f, 3600.0f, 500.0, seg);
    static fire_out_t o;
    for (size_t pi = 0; pi < sizeof(pn) / sizeof(pn[0]); pi++) for (size_t w = 0; w < 2; w++) {
        sfe_zone_t z[SFE_MAX_ZONES];
        for (int i = 0; i < NZ; i++) sfe_bootstrap_zone(1000.0f, &z[i]);
        s_preset_name = pn[pi];
        fault_spec_t fs = {F_HALF, 0, where[w].at_c, where[w].at_peak, false, 0.0f};
        firing(&k_cfgs[0], z, false, seg, ns, &fs, 600.0, -1, 60.0, &o);
        s_preset_name = NULL;
        char th[96];
        if (!o.injected) { printf("| %s | %s | (not injected) |\n", pn[pi], where[w].name); continue; }
        if (o.tripped) snprintf(th, sizeof(th), "%s%s (%.0f)", o.trip_pico ? "PICO " : "ESP ", o.trip_pico ? pico_reason_name(o.trip_reason) : esp_reason_name(o.trip_reason), o.trip_t);
        else snprintf(th, sizeof(th), "none: finishes short");
        printf("| %s | %s | %s | %.0f | %d / %d |\n", pn[pi], where[w].name, th, (double)o.s_max, s_ftc[0].probes_pre, s_ftc[0].probes_post);
        if (getenv("KILN_FTC_SHADOW_STATS")) { char lab[96]; snprintf(lab, sizeof(lab), "%s %s", pn[pi], where[w].name); ftc_dstat(lab, "preset", o.inj_t, o.tripped ? o.inj_t + o.trip_t : -1.0, 0); ftc_fstat(lab, "preset", o.inj_t, o.tripped ? o.inj_t + o.trip_t : -1.0, 0); }
        fflush(stdout);
    }
}
static bool ftc_rows_on(const char *r) { const char *e = getenv("KILN_FTC_ROWS"); return e && strstr(e, r); }
/* ================================================================================================================
 * weak-top study (docs/sim/WEAKTOP_STUDY.md), KILN_TUBE_PART=wtop. KILN_WT_SECTIONS = digits of the sections to run (default all):
 *   1 timeline of the slow-variant cone 10, 2 built-in catalogue profiles, 3 sensitivity, 5 fix prototypes.
 * Zones here are in SIM order: 0 bottom, 1 middle, 2 top.
 * ================================================================================================================ */
typedef struct { bool have; int variant; float ratio; sfe_zone_t z[SFE_MAX_ZONES]; bool fz_on; zone_cfg_t fz[NZ]; } wt_gain_t;
static wt_gain_t s_wt_gc[16];
static const wt_gain_t *wt_gains(int variant, float ratio)
{
    for (int i = 0; i < 16; i++) if (s_wt_gc[i].have && s_wt_gc[i].variant == variant && fabsf(s_wt_gc[i].ratio - ratio) < 1e-6f) return &s_wt_gc[i];
    wt_gain_t *g = NULL;
    for (int i = 0; i < 16; i++) if (!s_wt_gc[i].have) { g = &s_wt_gc[i]; break; }
    if (!g) return NULL;
    s_owner_variant = variant, s_wt_top_ratio = ratio;
    own_defaults(SIM_OWNER_TC_TUBE);
    run_autotune(2);
    const at_out_t *a = &s_at_out[2];
    printf("  [autotune variant %d top ratio %.2f: state %d, %.2f h, flags 0x%05X, Kp %.4f / %.4f / %.4f, Ti %.0f / %.0f / %.0f s]\n", variant, (double)ratio, (int)a->o.state, a->o.ticks / 3600.0, (unsigned)a->o.flags,
           (double)a->o.res[0].kp, (double)a->o.res[1].kp, (double)a->o.res[2].kp, (double)a->o.res[0].ti_s, (double)a->o.res[1].ti_s, (double)a->o.res[2].ti_s);
    memset(g, 0, sizeof(*g));
    if (!gains_for(2, g->z, &g->fz_on)) { s_wt_top_ratio = 0.0f; s_owner_variant = -1; return NULL; }
    memcpy(g->fz, s_fz, sizeof(g->fz));
    g->have = true, g->variant = variant, g->ratio = ratio;
    s_wt_top_ratio = 0.0f, s_owner_variant = -1;
    return g;
}
/* the harness's plain schedules, as part_ownerreal builds them: fi 0 bisque 04, 1 glaze 6, 2 cone 10; arm 0 = hold 0 */
static int wt_plain(int fi, float *pk, sfe_seg_t *seg, float *rate, const char **label)
{
    const char *l = fi == 0 ? "04" : (fi == 1 ? "6" : "10");
    *label = l;
    *rate = 60.0f;
    if (fi == 0) {
        *pk = cone_c("04");
        seg[0] = (sfe_seg_t){60.0f, 90.0f, 3600.0f};
        seg[1] = (sfe_seg_t){150.0f, *pk, 0.0f};
        return 2;
    }
    return sched_cone(l, fi == 2, fi == 2 ? 100.0f : 150.0f, 0, pk, seg);
}
typedef struct { const char *code, *label; int n; sfe_seg_t s[8]; } wt_prof_t;
/* the zone max_temp_c / Pico abs_max_temp_c margin above a plan peak that reaches the owner limit: a real setup sets its ceiling above the highest programmed setpoint (here +30 C = the 10 C setpoint overshoot plus the 20 C a guard 5 / ceiling check needs so the programmed peak is not itself a trip) */
#define WT_KILN_MARGIN_C 30.0f
/* firmware catalogue (profiles_builtin_table.inc, read only), segments as {rate C/h, target C, hold s}. C10RPL's 0 C/h drop and cool rates (as fast as possible) become 500 and 150 C/h here. */
static const wt_prof_t k_wt_prof[] = {
    {"BTFB04", "04", 5, {{66, 121, 0}, {166, 537, 0}, {83, 593, 0}, {100, 923, 0}, {60, 1062, 0}}},
    {"BTSB04", "04", 5, {{44, 121, 0}, {111, 537, 0}, {55, 593, 0}, {100, 913, 0}, {44, 1052, 0}}},
    {"BRTF6", "6", 2, {{316, 1083, 0}, {111, 1222, 0}}},
    {"BRTS6", "6", 3, {{83, 121, 0}, {222, 1083, 0}, {66, 1222, 0}}},
    {"C6PLST", "6", 3, {{55, 121, 3600}, {194, 1148, 0}, {60, 1204, 600}}},
    {"C10COOL", "10", 3, {{100, 600, 0}, {60, 1285, 0}, {80, 1000, 0}}}, /* a slow cone 10 ramp, then a controlled cool: the heating end must not drag the cool segment off the lowest reading (HIGH-1) */
    {"C10COOL300", "10", 3, {{100, 600, 0}, {60, 1285, 0}, {300, 1000, 0}}}, /* the same plan with a faster controlled cool (endrule2 forecast table) */
    {"C10COOLIO", "10", 3, {{100, 600, 0}, {60, 1285, 1800}, {80, 1000, 0}}}, /* C10COOL with a 30 min blocking relay/IO dwell at the peak between the tail and the cool (the executor's profile has it as an IO segment) */
    {"C10COOL60", "10", 3, {{100, 600, 0}, {60, 1285, 0}, {60, 1000, 0}}}, /* ... and a slower one */
    {"C10COOL150", "10", 3, {{100, 600, 0}, {60, 1285, 0}, {150, 1000, 0}}}, /* a user-style cone 10 profile with a 150 C/h programmed cool to 1000 C (endrule3 real-executor table) */
    {"C10RPL", "10", 6, {{10, 120, 0}, {50, 550, 0}, {100, 980, 0}, {50, 1300, 0}, {500, 1280, 1800}, {150, 30, 0}}},
};
typedef struct { double cact[NZ], cfc[NZ]; double off[NZ]; float peak[NZ]; double t_end_h, t_fix_h, t_cone0_h[NZ], lock_h, dlock_h, stretch_h, arr_h, spread; unsigned wzr_mask, wzr_reason, wzr_n; int trips, trips_pre; bool trips_capped; bool ok; double offo[NZ], offf[NZ], offt[NZ], dfc[NZ]; double t_floor_h; int eng; } wt_res_t; /* offo/offf: true-field excess in the plan's FIRING cone (local cones) against the original / the run plan */
static fire_out_t s_wt_o;
static bool s_wt_dwell0 = true; /* a hold-0 peak segment gets the 1 s dwell phase production enters (the arrival gate and hold clock run); false = the rehearsal harness (the run ends at the end of the ramp) */
static double wt_plan_f(const sfe_seg_t *seg, int ns, int cone_idx);
static double wt_plan_tail_f(const sfe_seg_t *seg, int ns, int cone_idx, double coast_df);
static fault_spec_t s_wt_fs;
static bool s_wt_fs_on;
static fault_spec_t s_wt_fault_req; /* a fault the wtop row injects into the run (KILN_WT_FAULT=dead|half or a pin); f == F_NONE: none */
static double s_wt_pin_delay_s;     /* first trip after the injection: seconds after it (-1 none), and its guard name */
static char s_wt_pin_guard[24];
static int s_wt_pin_trips[3]; /* wt7_row: the guard trips of its three columns (weak release off / ON with the heating end / ON alone) */
static wt_res_t wt_fire(const sfe_zone_t z[SFE_MAX_ZONES], bool fz_on, const wt_gain_t *gg, const sfe_seg_t *seg, int ns, int cone_idx, float rate, int witness_seg)
{
    if (gg) for (int i = 0; i < NZ; i++) s_fz[i] = gg->fz[i];
    s_witness_seg = witness_seg;
    int pk = 0;
    for (int k = 0; k < ns; k++) if (seg[k].target_c > seg[pk].target_c) pk = k;
    s_dwell1s_seg = (s_wt_dwell0 && seg[pk].hold_s <= 0.0f) ? pk : -1;
    s_tl_on = true;
    firing(&k_cfgs[2], z, fz_on, seg, ns, s_wt_fs_on ? &s_wt_fs : NULL, 0.0, cone_idx, rate, &s_wt_o);
    s_tl_on = false, s_witness_seg = -1, s_dwell1s_seg = -1;
    wt_res_t r;
    memset(&r, 0, sizeof(r));
    r.ok = s_wt_o.cone_ok;
    for (int i = 0; i < NZ; i++) r.off[i] = s_wt_o.cone_end[0][i], r.peak[i] = s_wt_o.s_peak_z[i], r.t_cone0_h[i] = s_wt_o.t_cone0[i] / 3600.0;
    r.t_end_h = s_wt_o.t_end / 3600.0, r.t_fix_h = s_wt_o.t_fix / 3600.0, r.spread = s_wt_o.spread_max_c;
    for (int i = 0; i < NZ; i++) r.cact[i] = s_wt_o.cone_tail[0][i], r.cfc[i] = s_wt_o.coast_fc[i];
    r.lock_h = s_wt_o.r.ramp_lock_s / 3600.0, r.dlock_h = s_wt_o.r.dwell_lock_s / 3600.0, r.stretch_h = s_wt_o.r.stretch_s / 3600.0, r.arr_h = s_wt_o.r.arrival_wait_s / 3600.0;
    if (s_tl_n > 0) r.wzr_mask = s_tl[s_tl_n - 1].pr.wzr_mask, r.wzr_reason = s_tl[s_tl_n - 1].pr.wzr_reason, r.wzr_n = s_tl[s_tl_n - 1].pr.wzr_n_rel;
    { int tot = 0, pre = 0; for (int q = 0; q < NREASON; q++) tot += s_wt_o.g.esp_by[q]; for (int q = 0; q < NPREASON; q++) tot += s_wt_o.g.pico_by[q];
      for (int q = 0; q < s_wt_o.g.n_ev; q++) if (s_wt_o.g.ev[q].t < s_wt_o.t_end) pre++;
      r.trips = tot, r.trips_pre = pre, r.trips_capped = tot > s_wt_o.g.n_ev;
      if (tot > 0) { printf("  TRIPS of this run (%d, first %d listed):\n", tot, s_wt_o.g.n_ev < 6 ? s_wt_o.g.n_ev : 6); print_trips(&s_wt_o.g, 1e18); } } /* honest: the counters, not the capped event buffer; trips before the end of the hold from the stored events (>= when the buffer is full) */
    return r;
}
static const wt_gain_t *wt_good(void) { return wt_gains(0, 0.0f); } /* the nominal variant's FULL (relay) autotune result: good gains and model, used for every plant so the rows differ only in the plant and the mechanisms */
static void wt_print_hdr(void)
{
    printf("\n| case | wzr | fix | cone offset S bot/mid/top | peak S bot/mid/top (C) | spread (C) | end of hold (h) | S reaches cone at (h) bot/mid/top | lock ramp/dwell, stretch, gate wait (h) | release mask/reason | trips |\n|---|---|---|---|---|---|---|---|---|---|---|\n");
}
static void wt_print(const char *name, const char *wzr, const char *fix, const wt_res_t *r)
{
    if (!r->ok) { printf("| %s | %s | %s | DID NOT FINISH | | | | | | | %d |\n", name, wzr, fix, r->trips); return; }
    printf("| %s | %s | %s | %+.2f / %+.2f / %+.2f | %.0f / %.0f / %.0f | %.0f | %.2f | %.2f / %.2f / %.2f | %.2f / %.2f, %.2f, %.2f | %x/%u | %d |\n", name, wzr, fix, r->off[0], r->off[1], r->off[2], (double)r->peak[0], (double)r->peak[1],
           (double)r->peak[2], r->spread, r->t_end_h, r->t_cone0_h[0], r->t_cone0_h[1], r->t_cone0_h[2], r->lock_h, r->dlock_h, r->stretch_h, r->arr_h, r->wzr_mask, r->wzr_reason, r->trips);
}
static void wt_timeline(double t_from_h, double t_to_h)
{
    if (s_tl_n > 0) printf("WP-WZ cone set at the end of the run: valid %d, firing cone idx %d, guard cone idx %d, guard limit F %.3f\n", (int)s_tl[s_tl_n - 1].pr.wzr_cones_valid, s_tl[s_tl_n - 1].pr.wzr_firing_cone, s_tl[s_tl_n - 1].pr.wzr_guard_cone, (double)s_tl[s_tl_n - 1].pr.wzr_glim);
    printf("\nTimeline (5 min steps, sim zone order bottom/mid/top; sp = setpoint, rd = controller reading, S = true field, duty = 5 min mean PID duty, cone = heat-work offset of S (reading-based in brackets); "
           "seg, ph R/D = ramp/dwell, L = ramp lock held (lagging mask), G = arrival gate waiting, X = auto-stretch, HC = hold clock state, TH = too-hot, FS = finish-short mask, lag = lag_held_s, wzr = released mask/held s, "
           "stretch/arr = stretch_total_s / arrival_wait_s)\n");
    printf("| t (h) | sp | rd | S | duty | cone S [reading] | seg ph | L | G | X | HC | TH | FS | lag s | wzr | stretch/arr s | E~ / S~ |\n|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    for (int k = 0; k < s_tl_n; k++) {
        const tl_row_t *r = &s_tl[k];
        if (r->t / 3600.0 < t_from_h || r->t / 3600.0 > t_to_h) continue;
        printf("| %.2f | %.0f/%.0f/%.0f | %.0f/%.0f/%.0f | %.0f/%.0f/%.0f | %.2f/%.2f/%.2f | %+.2f/%+.2f/%+.2f [%+.2f/%+.2f/%+.2f] | %d %c | %x | %d | %d | %d | %d | %x | %.0f/%.0f/%.0f | %x/%.0f | %.0f/%.0f | %.2f / %.2f |\n", r->t / 3600.0,
               (double)r->sp[0], (double)r->sp[1], (double)r->sp[2], (double)r->rd[0], (double)r->rd[1], (double)r->rd[2], (double)r->s[0], (double)r->s[1], (double)r->s[2], (double)r->duty[0], (double)r->duty[1], (double)r->duty[2],
               (double)r->cone_s[0], (double)r->cone_s[1], (double)r->cone_s[2], (double)r->cone_m[0], (double)r->cone_m[1], (double)r->cone_m[2], r->seg, r->dwelling ? 'D' : 'R', (unsigned)r->pr.lag_mask, r->arr ? 1 : 0,
               r->stretched ? 1 : 0, (int)r->pr.hold_clock_state, r->pr.too_hot ? 1 : 0, (unsigned)r->fs_mask, (double)r->pr.lag_held_s[0], (double)r->pr.lag_held_s[1], (double)r->pr.lag_held_s[2], (unsigned)r->pr.wzr_mask,
               (double)r->pr.wzr_held_s, (double)r->pr.stretch_total_s, (double)r->pr.arrival_wait_s, (double)r->e_est, (double)r->s_est);
    }
}
/* ---- weaktop phase 2: every row of the phase 1 tables under three variants (docs/sim/WEAKTOP_STUDY.md) ----
 * off = no weak release at all (the executor before WP-WZ); A = the executor's real release + production lead back-off, the heating ends when the lead excess
 * E >= 0 while a zone is held back (the phase 1 zero-excess F3g, on the production inputs); B = the shipped rule: the heating ends when E >= S and E >= 0, or E >= 0.30 cone.
 * Offsets are scored against the PLANNED heat work of the schedule (a designed offset such as C10RPL's 1280 C hold is not an error). */
typedef struct { const char *name; int v; float ratio; const char *preset; int wz; int prof; int fi; bool own; int trim_zone; float trim_c; float ext_min; } wt7_case_t;
static double wt_plan_f(const sfe_seg_t *seg, int ns, int cone_idx)
{
    witness_seg_t w[8];
    for (int k = 0; k < ns && k < 8; k++) w[k] = (witness_seg_t){seg[k].target_c, seg[k].rate_c_per_hr, seg[k].hold_s / 60.0f};
    witness_fc_in_t in;
    memset(&in, 0, sizeof(in));
    if (ns >= 2 && seg[ns - 1].target_c < seg[ns - 2].target_c) ns--; /* the end of the hold: a programmed final cool is not part of the 'to end of hold' plan */
    in.seg = w, in.n = ns, in.start_c = 20.0f, in.peak_idx = witness_peak_index(w, ns), in.fast_rate_c_hr = 60.0f;
    in.peak_hold_min = w[in.peak_idx].hold_min;
    for (int k = in.peak_idx + 1; k < ns; k++) if (w[k].target_c >= w[in.peak_idx].target_c - WZR_PLAN_TAIL_C) in.n = k + 1;
    if (in.n < in.peak_idx + 1) in.n = in.peak_idx + 1;
    return witness_forecast_f(cone_idx, 0.0, 0.0, 0.0, &in);
}
/* the plan through the tail: all programmed segments down to peak - 150 C (the last one clamped to it). Where the plan stops above that floor, or a falling
 * segment has no rate (free cool), the plan side adds coast_df: the heat work the OFF run's own natural coast of that zone accumulated from the end of its hold
 * to the floor, so both sides coast through the same plant (the A / B runs differ from it only by where they start to cool) */
static double wt_plan_tail_f(const sfe_seg_t *seg, int ns, int cone_idx, double coast_df)
{
    witness_seg_t w[8];
    for (int k = 0; k < ns && k < 8; k++) w[k] = (witness_seg_t){seg[k].target_c, seg[k].rate_c_per_hr, seg[k].hold_s / 60.0f};
    const int pk = witness_peak_index(w, ns);
    const float floor_c = w[pk].target_c - 150.0f;
    int n = ns;
    bool coast = false;
    for (int k = pk + 1; k < ns; k++) {
        if (w[k].target_c <= w[k - 1].target_c && !(w[k].rate_c_hr > 0.0f)) coast = true;
        if (w[k].target_c <= floor_c) { w[k].target_c = floor_c, w[k].hold_min = 0.0f; n = k + 1; break; }
    }
    if (w[n - 1].target_c > floor_c) coast = true;
    witness_fc_in_t in;
    memset(&in, 0, sizeof(in));
    in.seg = w, in.n = n, in.start_c = 20.0f, in.peak_idx = pk, in.fast_rate_c_hr = 60.0f;
    in.peak_hold_min = w[pk].hold_min;
    return witness_forecast_f(cone_idx, 0.0, 0.0, 0.0, &in) + (coast ? coast_df : 0.0);
}
/* the plan's own firing cone and its ln F per cone (what the rule uses): the frame the study scores in */
static bool wt_firing_frame(const sfe_seg_t *seg, int ns, int *xc, double *lpc)
{
    witness_seg_t ws[8];
    for (int k = 0; k < ns && k < 8; k++) ws[k] = (witness_seg_t){seg[k].target_c, seg[k].rate_c_per_hr, seg[k].hold_s / 60.0f};
    static wzr_cone_cache_t cc;
    memset(&cc, 0, sizeof cc);
    if (!wzr_cone_cache_refresh(&cc, ws, ns, 6.0f) || !(cc.ln_per_cone > 0.0)) return false;
    *xc = cc.set.firing, *lpc = cc.ln_per_cone;
    return true;
}
static double wt_plan_off(const sfe_seg_t *seg, int ns, int cone_idx, float rate)
{
    witness_seg_t w[8];
    for (int k = 0; k < ns && k < 8; k++) w[k] = (witness_seg_t){seg[k].target_c, seg[k].rate_c_per_hr, seg[k].hold_s / 60.0f};
    witness_fc_in_t in;
    memset(&in, 0, sizeof(in));
    if (ns >= 2 && seg[ns - 1].target_c < seg[ns - 2].target_c) ns--; /* the end of the hold: a programmed final cool is not part of the 'to end of hold' plan */
    in.seg = w, in.n = ns, in.start_c = 20.0f, in.peak_idx = witness_peak_index(w, ns), in.fast_rate_c_hr = 60.0f;
    in.peak_hold_min = w[in.peak_idx].hold_min;
    for (int k = in.peak_idx + 1; k < ns; k++) if (w[k].target_c >= w[in.peak_idx].target_c - WZR_PLAN_TAIL_C) in.n = k + 1;
    if (in.n < in.peak_idx + 1) in.n = in.peak_idx + 1;
    const double f = witness_forecast_f(cone_idx, 0.0, 0.0, 0.0, &in);
    return isfinite(f) ? cone_offset(cone_idx, f, rate) : NAN;
}
/* the scorer's cone unit against the rule's: ln F per cone of the LABEL cone over ln F per cone of the plan's own firing cone (offsets x this = local cones) */
static double wt_unit(const sfe_seg_t *seg, int ns, int cone_idx)
{
    witness_seg_t ws[8];
    for (int k = 0; k < ns && k < 8; k++) ws[k] = (witness_seg_t){seg[k].target_c, seg[k].rate_c_per_hr, seg[k].hold_s / 60.0f};
    static wzr_cone_cache_t cc;
    memset(&cc, 0, sizeof cc);
    if (!wzr_cone_cache_refresh(&cc, ws, ns, 6.0f) || !(cc.ln_per_cone > 0.0)) return 1.0;
    const int nb = witness_neighbour_cone(cone_idx, +1);
    const double lab = nb >= 0 ? wzr_ln_per_cone(cone_idx, nb) : 0.0;
    return lab > 0.0 ? lab / cc.ln_per_cone : 1.0;
}
static void wt7_row(const wt7_case_t *c)
{
    { const char *flt = getenv("KILN_WT7"); if (flt && !strstr(c->name, flt)) return; } /* KILN_WT7=<substring of a row name> runs only those rows */
    g_sfe_io_dwell_min = strstr(c->name, "C10COOLIO") ? 30.0f : 0.0f, g_sfe_io_after_seg = strstr(c->name, "C10COOLIO") ? 1 : -1; /* endrule2: the IO row's blocking dwell */
    const struct { bool wzr; int mode; } vv[3] = {{false, 0}, {true, getenv("KILN_WT_A1") ? 1 : 2}, {true, 0}}; /* KILN_WT_A1=1: the A column runs with the heating-end rule ignored (weak-release alone) */
    wt_res_t r[3];
    double plan = NAN, unit = 1.0, plan_ext = NAN;
    for (int k = 0; k < 3; k++) {
        float pk, rate = 60.0f;
        const char *lab;
        sfe_seg_t seg[8];
        int ns;
        if (c->prof >= 0) {
            const wt_prof_t *p = &k_wt_prof[c->prof];
            int pks = 0;
            for (int q = 0; q < p->n; q++) if (p->s[q].target_c > p->s[pks].target_c) pks = q;
            memcpy(seg, p->s, sizeof(seg));
            ns = p->n, rate = p->s[pks].rate_c_per_hr, lab = p->label, pk = p->s[pks].target_c;
        } else {
            ns = wt_plain(c->fi, &pk, seg, &rate, &lab);
        }
        const int ci = cone_index(lab);
        const wt_gain_t *g = c->own ? wt_gains(c->v, 0.0f) : wt_good();
        sfe_zone_t zb[SFE_MAX_ZONES];
        const sfe_zone_t *zp = g ? g->z : NULL;
        bool fzo = g ? g->fz_on : false;
        const wt_gain_t *gp = g;
        if (c->preset) {
            for (int i = 0; i < NZ; i++) sfe_bootstrap_zone(pk, &zb[i]);
            zp = zb, fzo = false, gp = NULL;
            s_preset_name = c->preset, s_weak_zone = c->wz, s_weak_frac = 0.85f;
        }
        if (!zp) { memset(&r[k], 0, sizeof(r[k])); continue; }
        s_wt_wzr = vv[k].wzr, s_wt_fin_mode = vv[k].mode, s_owner_variant = c->v, s_wt_top_ratio = c->ratio;
        sfe_seg_t seg_run[8];
        memcpy(seg_run, seg, sizeof(seg_run));
        float ext_min = c->ext_min;
        if (ext_min < 0.0f) { /* a production-sized look: time is added only against the measured shortfall of the looked-at (lowest) zone, at most WITNESS_ADD_MAX_MIN */
            static float sized = 0.0f;
            if (k == 0) {
                sized = 0.0f;
                int xc0 = 0; double lpc0 = 1.0;
                if (wt_firing_frame(seg, ns, &xc0, &lpc0)) {
                    s_wt_wzr = true, s_wt_fin_mode = 0, s_owner_variant = c->v, s_wt_top_ratio = c->ratio, s_wt_xc = xc0;
                    s_wt_trim_zone = c->trim_zone, s_wt_trim_c = c->trim_c;
                    (void)wt_fire(zp, fzo, gp, seg, ns, ci, rate, -1);
                    s_wt_trim_zone = -1, s_wt_trim_c = 0.0f;
                    double lo = 0.0;
                    for (int i = 0; i < NZ; i++) { const double o = log(s_wt_o.fx_end[0][i] / wt_plan_f(seg, ns, xc0)) / lpc0; if (o < lo) lo = o; }
                    const double need = -lo * lpc0; /* ln F to add */
                    int pk0 = 0;
                    for (int q = 0; q < ns; q++) if (seg[q].target_c > seg[pk0].target_c) pk0 = q;
                    const double f0 = wt_plan_f(seg, ns, xc0);
                    for (float e = 1.0f; e <= (float)WITNESS_ADD_MAX_MIN && need > 0.0; e += 1.0f) {
                        sfe_seg_t t[8];
                        memcpy(t, seg, sizeof(t));
                        t[pk0].hold_s += e * 60.0f;
                        sized = e;
                        if (log(wt_plan_f(t, ns, xc0) / f0) >= need) break;
                    }
                    printf("  (realistic look: lowest zone short %.2f cone of the firing cone at the end of the unextended B run; extension sized to %.0f min, cap %d)\n", -lo, (double)sized, (int)WITNESS_ADD_MAX_MIN);
                }
                s_wt_wzr = vv[k].wzr, s_wt_fin_mode = vv[k].mode;
            }
            ext_min = sized;
        }
        if (ext_min > 0.0f) { int pks = 0; for (int q = 0; q < ns; q++) if (seg_run[q].target_c > seg_run[pks].target_c) pks = q; seg_run[pks].hold_s += ext_min * 60.0f; } /* a witness look that extends the peak dwell: the plan the rule follows is the longer one, the score keeps the original plan */
        int xcr = ci;
        double lpcr = 1.0;
        if (!wt_firing_frame(seg_run, ns, &xcr, &lpcr)) xcr = ci, lpcr = 1.0;
        s_wt_xc = xcr;
        s_wt_trim_zone = c->trim_zone, s_wt_trim_c = c->trim_c;
        { float pkr = 0.0f; for (int q = 0; q < ns; q++) if (seg_run[q].target_c > pkr) pkr = seg_run[q].target_c; if (pkr >= 1295.0f) s_kiln_max_c = pkr + WT_KILN_MARGIN_C; } /* a plan whose peak is at or above the 1300 C owner limit (C10RPL) is run with the kiln maximum above its peak */
        if (getenv("KILN_WT_FAULT")) { /* KILN_WT_FAULT=dead|half, KILN_WT_FAULT_ZONE, KILN_WT_FAULT_AT (C, the faulted zone's true field) */
            memset(&s_wt_fault_req, 0, sizeof s_wt_fault_req);
            s_wt_fault_req.f = !strcmp(getenv("KILN_WT_FAULT"), "dead") ? F_DEAD : (!strcmp(getenv("KILN_WT_FAULT"), "weld") ? F_WELD : F_HALF); if (s_wt_fault_req.f == F_HALF) s_wt_fault_req.frac = 0.5f; /* ENDRULE2: weld = a welded relay (zone KILN_WT_FAULT_ZONE) */
            s_wt_fault_req.zone = getenv("KILN_WT_FAULT_ZONE") ? atoi(getenv("KILN_WT_FAULT_ZONE")) : 2;
            s_wt_fault_req.at_c = getenv("KILN_WT_FAULT_AT") ? (float)atof(getenv("KILN_WT_FAULT_AT")) : 1150.0f;
            if (getenv("KILN_WT_FAULT_AT") && !strcmp(getenv("KILN_WT_FAULT_AT"), "cool")) s_wt_fault_req.at_cool = true, s_wt_fault_req.at_c = 0.0f; /* inject when the programmed cool begins */
        }
        if (s_wt_fault_req.f != F_NONE) s_wt_fs = s_wt_fault_req, s_wt_fs_on = true;
        r[k] = wt_fire(zp, fzo, gp, seg_run, ns, ci, rate, -1);
        s_wt_fs_on = false;
        if (s_wt_fault_req.f != F_NONE) { /* the fault rows of 8.7: first trip after the injection */
            double first = -1.0; int fg = -1, fzn = -1; bool fp = false;
            for (int q = 0; q < s_wt_o.g.n_ev; q++) if (s_wt_o.injected && s_wt_o.g.ev[q].t >= s_wt_o.inj_t) { first = s_wt_o.g.ev[q].t, fg = s_wt_o.g.ev[q].reason, fzn = s_wt_o.g.ev[q].zone, fp = s_wt_o.g.ev[q].pico; break; }
            s_wt_pin_delay_s = first < 0.0 ? -1.0 : first - s_wt_o.inj_t;
            snprintf(s_wt_pin_guard, sizeof s_wt_pin_guard, "%s", first < 0.0 ? "none" : (fp ? pico_reason_name(fg) : esp_reason_name(fg)));
            if (getenv("KILN_WT_FAULT")) printf("FAULT %s k=%d: injected %d at %.2f h; first trip after it: %s zone %d at %.2f h (+%.0f s); events before the injection %d\n", c->name, k, (int)s_wt_o.injected, s_wt_o.inj_t / 3600.0,
                   first < 0.0 ? "none" : (fp ? pico_reason_name(fg) : esp_reason_name(fg)), fzn, first / 3600.0, first - s_wt_o.inj_t, (int)s_wt_o.false_trips); if (getenv("KILN_WT_FAULT")) printf("FAULTT %s k=%d: true sensor node of the faulted zone at the trip %.0f C (peak after %.0f C), element %.0f C\n", c->name, k, (double)s_wt_o.s_at_trip, (double)s_wt_o.s_max_post, (double)s_wt_o.e_at_trip);
        }
        if (getenv("KILN_WT_TRIPLOG")) for (int q = 0; q < s_wt_o.g.n_ev && q < 2; q++) printf("TRIP %s k=%d ev%d t=%.0f s (%.2f h; rule end %.2f h, hold end %.2f h) zone %d %s %s: %s\n", c->name, k, q, s_wt_o.g.ev[q].t, s_wt_o.g.ev[q].t / 3600.0, s_wt_o.t_fix / 3600.0, s_wt_o.t_end / 3600.0, s_wt_o.g.ev[q].zone, s_wt_o.g.ev[q].pico ? "pico" : "esp", s_wt_o.g.ev[q].pico ? pico_reason_name(s_wt_o.g.ev[q].reason) : esp_reason_name(s_wt_o.g.ev[q].reason), s_wt_o.g.ev[q].detail);
        s_kiln_max_c = 1300.0f;
        s_wt_trim_zone = -1, s_wt_trim_c = 0.0f;
        for (int i = 0; i < NZ; i++) {
            r[k].offo[i] = log(s_wt_o.fx_end[0][i] / wt_plan_f(seg, ns, xcr)) / lpcr;
            r[k].offf[i] = log(s_wt_o.fx_end[0][i] / wt_plan_f(seg_run, ns, xcr)) / lpcr;
        }
        r[k].t_floor_h = s_wt_o.t_floor > 0.0 ? s_wt_o.t_floor / 3600.0 : -1.0;
        for (int i = 0; i < NZ; i++) r[k].dfc[i] = s_wt_o.fx_tail[0][i] - s_wt_o.fx_end[0][i];
        for (int i = 0; i < NZ; i++) r[k].offt[i] = (r[k].t_floor_h > 0.0 && r[0].t_floor_h > 0.0) ? log(s_wt_o.fx_tail[0][i] / wt_plan_tail_f(seg, ns, xcr, r[0].dfc[i])) / lpcr : NAN;
        r[k].eng = g_sfe_wzr_engagements;
        if (k == 2 && strstr(c->name, "witness look")) TEST_CHECK(r[k].trips_pre == 0, "wtop: a witness-look row (the weak top crawling while the leads are backed off) has no trip before the end of the hold (laggard deferral of guard 1)");
        if (k == 2 && c->prof >= 0 && !strcmp(k_wt_prof[c->prof].code, "C10COOL") && g_sfe_fin_n > 0) {
            const double want = g_sfe_fin_minrd_c < g_sfe_fin_sp_c ? g_sfe_fin_minrd_c : g_sfe_fin_sp_c;
            printf("  (C10COOL heating end: setpoint after the end %.1f C, lowest reading %.1f C, schedule setpoint %.1f C)\n", g_sfe_fin_target_c, g_sfe_fin_minrd_c, g_sfe_fin_sp_c);
            /* NOTE: this row does not discriminate a stale back-off reference at the end (the end fires with a live candidate); the unit test with a planted stale wzr_low_c (test_wzr_review_delta) is the guard. */
            TEST_CHECK(g_sfe_fin_target_c >= want - 0.5 && g_sfe_fin_target_c <= want + WZR_LEAD_BACKOFF_C + 2.0 && g_sfe_fin_target_c <= g_sfe_fin_sp_c + 0.5, "wtop C10COOL: the heating end puts the setpoint at the leads' commanded setpoint (at most the back-off above the lowest reading) and never commands a rise");
        }
        if (k == 2 && c->prof >= 0 && c->v == 2 && !c->own && c->ratio == 0.0f) { /* endrule2 pins (slow variant, B column, tail frame, tolerance 0.06 cone): the end rule acts before a programmed cool */
            const char *cd = k_wt_prof[c->prof].code;
            if (!strcmp(cd, "C10COOL")) TEST_CHECK(fabs(r[k].offt[0] - 0.18) <= 0.06 && fabs(r[k].offt[1] - 0.20) <= 0.06 && fabs(r[k].offt[2] + 0.61) <= 0.06 && r[k].trips <= 1 && g_sfe_fin_n > 0,
                                                    "endrule2 pin: slow C10COOL, the rule ends the heating and the programmed cool follows: +0.18 / +0.20 / -0.61 cone (tail, +-0.06), AT MOST 1 guard trip over the whole run (c6slow: 0 with all zone windows in phase; the staggered windows of the real executor give guard 1 on the top zone at 18.63 h, rd 1261.9 sp 1282.9 duty 1.00, rise 2.42 C in 15 min)");
            if (!strcmp(cd, "C10RPL")) TEST_CHECK(fabs(r[k].offt[0] - 0.08) <= 0.06 && fabs(r[k].offt[1] - 0.09) <= 0.06 && fabs(r[k].offt[2] + 0.37) <= 0.06 && g_sfe_fin_n > 0 && r[k].trips <= 1 && r[k].trips_pre == 0,
                                                    "endrule2 pin: slow C10RPL (150 C/h cool), +0.08 / +0.09 / -0.37 cone (tail, +-0.06; the mirror still jumps over the tail hold the forecast counts, review round 3: the real executor row is +0.20 / +0.20 / -0.21); AT MOST 1 guard trip, none before the end of the hold: guard 2 on the top zone at 33.42 h in the programmed cool (KNOWN_ISSUES WT-COOL-G12, rd 1249.2 sp 1249.3)");
            if (!strcmp(cd, "C10COOLIO")) TEST_CHECK(fabs(r[k].offt[0] - 0.22) <= 0.08 && fabs(r[k].offt[1] - 0.23) <= 0.08 && fabs(r[k].offt[2] + 0.24) <= 0.08 && g_sfe_fin_n > 0 && r[k].trips <= 6 && r[k].trips_pre <= 1,
                                                    "endrule2 pin: slow C10COOLIO (a 30 min blocking IO dwell between the tail and the cool): +0.22 / +0.23 / -0.24 cone (tail, +-0.08; c6slow: was +0.10 / +0.12 / -0.32 with all zone windows in phase, moved by the staggered windows of the real executor), AT MOST 6 trips (at most 1 before the scored end of the hold; was 5 and 0 with the windows in phase): guard 1 on the top zone at 20.57 / 20.82 h (blocking IO dwell held at the lowered target, rd 1254.7 / 1256.1 sp 1261.9, the saturated weak top, same class as the off column G1 zone 2 19.14 h), guard 2 at 21.09 / 21.16 / 21.26 h in the programmed cool (WT-COOL-G12)");
        }
        s_wt_xc = -1;
        if (getenv("KILN_WT_DBG") && k == 2) printf("DBG %s: finish at %.3f h, end %.3f h, reading-based (n=1) %+.2f / %+.2f / %+.2f, node (n=2) %+.2f / %+.2f / %+.2f, load (n=3) %+.2f / %+.2f / %+.2f, true S %+.2f / %+.2f / %+.2f\n", c->name, s_wt_o.t_fix / 3600.0, s_wt_o.t_end / 3600.0, s_wt_o.cone_end[1][0], s_wt_o.cone_end[1][1], s_wt_o.cone_end[1][2], s_wt_o.cone_end[2][0], s_wt_o.cone_end[2][1], s_wt_o.cone_end[2][2], s_wt_o.cone_end[3][0], s_wt_o.cone_end[3][1], s_wt_o.cone_end[3][2], s_wt_o.cone_end[0][0], s_wt_o.cone_end[0][1], s_wt_o.cone_end[0][2]);
        if (k == 0) plan = wt_plan_off(seg, ns, ci, rate), unit = wt_unit(seg, ns, ci), plan_ext = wt_plan_off(seg_run, ns, ci, rate);
        s_wt_wzr = false, s_wt_fin_mode = 0, s_owner_variant = -1, s_wt_top_ratio = 0.0f, s_preset_name = NULL, s_weak_zone = -1;
    }
    printf("| %s | %+.2f | %.2f |", c->name, plan, unit);
    for (int k = 0; k < 3; k++) {
        if (!r[k].ok) { printf(" DID NOT FINISH | |"); continue; }
        printf(" tail %+.2f / %+.2f / %+.2f ; hold %+.2f / %+.2f / %+.2f | %.2f%s |", r[k].offt[0], r[k].offt[1], r[k].offt[2], r[k].offo[0], r[k].offo[1], r[k].offo[2], r[k].t_end_h, k && r[k].t_fix_h > 0.0 ? "*" : "");
    }
    for (int q = 0; q < 3; q++) s_wt_pin_trips[q] = r[q].trips;
    printf(" %s%d (%d) / %s%d (%d) / %s%d (%d) | engagements A / B %d / %d | B label-cone local (old unit) %+.2f / %+.2f / %+.2f |\n", r[0].trips_capped ? ">=" : "", r[0].trips, r[0].trips_pre, r[1].trips_capped ? ">=" : "", r[1].trips, r[1].trips_pre, r[2].trips_capped ? ">=" : "", r[2].trips, r[2].trips_pre, r[1].eng, r[2].eng, (r[2].off[0] - plan) * unit, (r[2].off[1] - plan) * unit, (r[2].off[2] - plan) * unit);
    if (c->ext_min != 0.0f && r[2].ok) printf("  (the same row scored against the EXTENDED plan, firing-cone local cones: off %+.2f / %+.2f / %+.2f, B %+.2f / %+.2f / %+.2f)\n", r[0].offf[0], r[0].offf[1], r[0].offf[2], r[2].offf[0], r[2].offf[1], r[2].offf[2]);
    for (int k = 1; k < 3; k++) {
        if (!r[k].ok || !(r[k].t_fix_h > 0.0)) continue;
        printf("COAST %s %s forecast %+.3f / %+.3f / %+.3f actual %+.3f / %+.3f / %+.3f local cone\n", c->name, k == 1 ? "A" : "B", r[k].cfc[0], r[k].cfc[1], r[k].cfc[2], r[k].cact[0] * unit, r[k].cact[1] * unit, r[k].cact[2] * unit);
    }
}
/* the reach of the laggard deferral, pinned: a dead element in a CURRENT laggard is caught by the drift guard (guard 4, slow cone 10); in a zone that is not a current candidate guard 1 still catches it (slow BRTF6) */
static void wt_fault_pins(void)
{
    if (getenv("KILN_WT7")) return;
    int bp = -1;
    for (size_t k = 0; k < sizeof(k_wt_prof) / sizeof(k_wt_prof[0]); k++) if (!strcmp(k_wt_prof[k].code, "BRTF6")) bp = (int)k;
    printf("\n### 7b. a dead element in the laggard zone while a back-off is engaged (the rows below are the faulted runs; pinned: guard 4 catches it)\n");
    memset(&s_wt_fault_req, 0, sizeof s_wt_fault_req);
    s_wt_fault_req.f = F_DEAD, s_wt_fault_req.zone = 0, s_wt_fault_req.at_c = 1150.0f;
    { wt7_case_t c = {"slow BRTF6, dead element in zone 0 at 1150 C", 2, 0.0f, NULL, -1, bp, 0, false}; wt7_row(&c); }
    printf("  pin slow BRTF6: first trip after the fault %s at +%.0f s\n", s_wt_pin_guard, s_wt_pin_delay_s);
    TEST_CHECK(strstr(s_wt_pin_guard, "G1") != NULL && s_wt_pin_delay_s >= 150.0 && s_wt_pin_delay_s <= 380.0, "wtop: slow BRTF6, dead element in a zone that is not a current candidate: the deferral does not reach it, guard 1 catches it at +317 s with relief forced off, +170 s with relief on (window timing: dev count-mode guard 4 trip at 19047 s clears the zone state)");
    s_wt_fault_req.zone = 2, s_wt_fault_req.at_c = 1220.0f;
    { wt7_case_t c = {"slow plain cone 10, dead element in zone 2 at 1220 C", 2, 0.0f, NULL, -1, -1, 2, false}; wt7_row(&c); }
    printf("  pin slow cone 10: first trip after the fault %s at +%.0f s\n", s_wt_pin_guard, s_wt_pin_delay_s);
    TEST_CHECK(strstr(s_wt_pin_guard, "G4") != NULL && s_wt_pin_delay_s >= 600.0 && s_wt_pin_delay_s <= 700.0, "wtop: slow cone 10, dead element in the laggard: caught by guard 4 at about +626 s");
    memset(&s_wt_fault_req, 0, sizeof s_wt_fault_req);
}
static void wt7_all(void)
{
    static const char *const vn[3] = {"nominal", "fast", "slow"};
    printf("\n### 7. two variants on every phase 1 row (offset of the TRUE field S, bottom / mid / top, in cones against the PLANNED heat work; end of hold in h, * = the heating was ended by the rule)\n");
    printf("| case | plan vs chart (cone-10 units) | label / firing ln F per cone (x, info) | off: bot / mid / top (firing-cone local cones, true field; tail = both sides through the tail to peak-150 C, hold = both sides cut at the end of the hold) | h | A zero-excess: tail ; hold | h | B equal-miss + cap 0.30: tail ; hold | h | trips off / A / B (total, before the end of the hold) | lead back-off engagements | B in the label cone (old unit) |\n|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    char nm[96];
    static const char *const pl[3] = {"04", "6", "10"};
    for (int v = 0; v < 3; v++) {
        for (int fi = 0; fi < 3; fi++) {
            snprintf(nm, sizeof(nm), "%s plain cone %s", vn[v], pl[fi]);
            wt7_case_t c = {nm, v, 0.0f, NULL, -1, -1, fi, false, -1, 0.0f, 0.0f};
            wt7_row(&c);
        }
        for (size_t k = 0; k < sizeof(k_wt_prof) / sizeof(k_wt_prof[0]); k++) {
            snprintf(nm, sizeof(nm), "%s %s", vn[v], k_wt_prof[k].code);
            wt7_case_t c = {nm, v, 0.0f, NULL, -1, (int)k, 0, false};
            wt7_row(&c);
        }
    }
    {
        wt7_case_t c = {"slow cone 10, slow's own autotune gains", 2, 0.0f, NULL, -1, -1, 2, true};
        wt7_row(&c);
        wt7_case_t ct = {"slow cone 10, witness trim +5 C on the Mid lead from the start", 2, 0.0f, NULL, -1, -1, 2, false, 1, 5.0f, 0.0f};
        wt7_row(&ct);
        wt7_case_t ce = {"slow cone 10, STRESS: a witness look extends the peak dwell by a fixed 20 min (plan scored without it)", 2, 0.0f, NULL, -1, -1, 2, false, -1, 0.0f, 20.0f};
        wt7_row(&ce);
        wt7_case_t cr = {"slow cone 10, a production-sized witness look (extension = the measured shortfall, at most 45 min; plan scored without it)", 2, 0.0f, NULL, -1, -1, 2, false, -1, 0.0f, -1.0f};
        wt7_row(&cr);
    }
    static const struct { int v; float ratio; } cs[] = {{2, 1.0f}, {0, 0.90f}, {0, 0.85f}, {0, 0.80f}, {0, 0.75f}, {1, 0.80f}, {1, 0.75f}};
    for (size_t k = 0; k < sizeof(cs) / sizeof(cs[0]); k++) {
        snprintf(nm, sizeof(nm), "%s cone 10, Top x%.2f of Mid", vn[cs[k].v], (double)cs[k].ratio);
        wt7_case_t c = {nm, cs[k].v, cs[k].ratio, NULL, -1, -1, 2, false};
        wt7_row(&c);
    }
    static const char *const pn[] = {"size_3h_3z", "size_6h_3z"};
    for (int pi = 0; pi < 2; pi++) for (int wz = 2; wz >= 0; wz -= 2) {
        snprintf(nm, sizeof(nm), "%s cone 10, zone %d at 0.85", pn[pi], wz);
        wt7_case_t c = {nm, -1, 0.0f, pn[pi], wz, -1, 2, false};
        wt7_row(&c);
    }
    {   /* the unit of a 'cone': the executor rule counts cones of the firing cone the witness engine picks for the plan (ln F between its chart point and the next hotter cone's);
         * this table's scorer counts equivalent-temperature offsets in units of the LABEL cone's spacing (cone_offset). They agree when the plan sits at its label cone. */
        const wt_prof_t *p = NULL;
        for (size_t k = 0; k < sizeof(k_wt_prof) / sizeof(k_wt_prof[0]); k++) if (!strcmp(k_wt_prof[k].code, "C10RPL")) p = &k_wt_prof[k];
        sfe_seg_t sg[8]; float pkc, rt; const char *lb;
        const int nsp = wt_plain(2, &pkc, sg, &rt, &lb);
        for (int w = 0; w < 2; w++) {
            const sfe_seg_t *ss = w ? (p ? p->s : NULL) : sg;
            const int nn = w ? (p ? p->n : 0) : nsp;
            if (!ss) continue;
            witness_seg_t ws[8];
            for (int k = 0; k < nn && k < 8; k++) ws[k] = (witness_seg_t){ss[k].target_c, ss[k].rate_c_per_hr, ss[k].hold_s / 60.0f};
            static wzr_cone_cache_t cc;
            memset(&cc, 0, sizeof cc);
            if (wzr_cone_cache_refresh(&cc, ws, nn, 6.0f)) printf("unit: %s plan: the rule's cone = firing cone %d to %d, ln F per cone %.3f\n", w ? "C10RPL" : "plain cone 10", cc.set.firing, cc.set.guard, cc.ln_per_cone);
        }
    }
}
/* ================================================================================================================
 * REHEARSAL 2026-12-21 (docs/sim/REHEARSAL_2026-12-21.md): KILN_TUBE_PART=rehearse, KILN_OWNERREAL_VARIANTS=<v> (one variant per process), KILN_REH_ROWS=B,C,D
 * (default B,C). Env-gated, default off; no production source. Autotune on the wizard settings (own_defaults tube tau 60), then the firings with that run's own gains,
 * the executor's weak-zone release as shipped (wzr on, finish mode 0), the 1 s dwell at a hold-0 peak (production), the CT path on (KILN_TUBE_CT).
 * B: catalogue and plain schedules. C: one reading dropout (TCD_OPEN) of 5 / 20 / 60 s on the top zone and on the middle (J7) zone, mid-ramp at 600 C and 60 s into the peak hold.
 * Cone scoring frame: offo = ln(F of the true field S at the end of the hold / F of the plan) / ln-F per cone of the plan's own firing cone (local cones, sign + = over-fired).
 * ================================================================================================================ */
typedef struct { const char *name; const char *label; int n; sfe_seg_t s[8]; } reh_prof_t;
static double reh_plan_h(const sfe_seg_t *seg, int ns)
{
    double t = 0.0, at = 20.0;
    for (int k = 0; k < ns; k++) { const double r = seg[k].rate_c_per_hr > 0.0f ? seg[k].rate_c_per_hr : 500.0; t += fabs(seg[k].target_c - at) / r * 3600.0 + seg[k].hold_s; at = seg[k].target_c; }
    return t / 3600.0;
}
typedef struct { double off[NZ], peak[NZ], end_h, plan_h, spread; int ntrips, ntrips_pre; bool ok; unsigned wzr_mask, wzr_reason; double lock_h, dlock_h, stretch_h, arr_h, t_fix_h; char first[260]; int rt, held, held_s; bool tripped_inj; bool injected, tripped; double abort_t_h, abort_s[NZ]; } reh_res_t;
static reh_res_t reh_run(const wt_gain_t *g, const reh_prof_t *p, const fault_spec_t *fs)
{
    reh_res_t r;
    memset(&r, 0, sizeof r);
    sfe_seg_t seg[8];
    printf("ROWSTART %s\n", p->name);   /* the dump lines (KILN_TUBE_DUMP) of this row follow */
    memcpy(seg, p->s, sizeof(seg));
    const int ns = p->n, ci = cone_index(p->label);
    float pkr = 0.0f, rate = 60.0f;
    int pks = 0;
    for (int q = 0; q < ns; q++) if (seg[q].target_c > pkr) pkr = seg[q].target_c, pks = q;
    rate = seg[pks].rate_c_per_hr;
    int xcr = ci;
    double lpcr = 1.0;
    if (!wt_firing_frame(seg, ns, &xcr, &lpcr)) xcr = ci, lpcr = 1.0;
    s_wt_wzr = true, s_wt_fin_mode = 0, s_owner_variant = g->variant, s_wt_top_ratio = 0.0f, s_wt_xc = xcr;
    if (pkr >= 1295.0f) s_kiln_max_c = pkr + WT_KILN_MARGIN_C;
    if (fs) s_wt_fs = *fs, s_wt_fs_on = true;
    wt_res_t w = wt_fire(g->z, g->fz_on, g, seg, ns, ci, rate, -1);
    s_wt_fs_on = false;
    s_kiln_max_c = 1300.0f, s_wt_xc = -1, s_wt_wzr = false, s_owner_variant = -1;
    r.ok = w.ok, r.end_h = w.t_end_h, r.plan_h = reh_plan_h(seg, ns), r.spread = w.spread, r.wzr_mask = w.wzr_mask, r.wzr_reason = w.wzr_reason, r.lock_h = w.lock_h, r.dlock_h = w.dlock_h, r.stretch_h = w.stretch_h, r.arr_h = w.arr_h, r.t_fix_h = w.t_fix_h;
    for (int i = 0; i < NZ; i++) { r.peak[i] = s_wt_o.s_peak_z[i]; r.off[i] = log(s_wt_o.fx_end[0][i] / wt_plan_f(seg, ns, xcr)) / lpcr; }
    r.injected = s_wt_o.injected, r.tripped = s_wt_o.tripped, r.ntrips = w.trips, r.ntrips_pre = w.trips_pre, r.rt = s_wt_o.rt_entries, r.held = s_wt_o.held_ev, r.held_s = s_wt_o.held_longest_s;
    snprintf(r.first, sizeof r.first, "-");
    r.abort_t_h = -1.0;
    if (s_wt_o.g.n_ev && !fs) {   /* what a real run would have at its abort: the last 5 min timeline row before the first trip */
        r.abort_t_h = s_wt_o.g.ev[0].t / 3600.0;
        for (int q = 0; q < s_tl_n; q++) if (s_tl[q].t <= s_wt_o.g.ev[0].t) for (int i = 0; i < NZ; i++) r.abort_s[i] = s_tl[q].s[i];
    }
    if (getenv("KILN_REH_TL") && !fs) { double a = 0.0, b = 1e9; sscanf(getenv("KILN_REH_TL"), "%lf,%lf", &a, &b); wt_timeline(a, b); }
    if (s_wt_o.g.n_ev) {
        const trip_ev_t *e = &s_wt_o.g.ev[0];
        snprintf(r.first, sizeof r.first, "%.0f s (%.2f h) %s %s zone %d: %s", e->t, e->t / 3600.0, e->pico ? "Pico" : "ESP", e->pico ? pico_reason_name(e->reason) : esp_reason_name(e->reason), e->zone, e->detail);
    }
    return r;
}
static void reh_print(const char *name, const char *tag, const reh_res_t *r, const reh_res_t *base, float pkplan)
{
    printf("| %s | %s | %s%s | %.2f / %.2f | %+.2f / %+.2f / %+.2f | %.0f / %.0f / %.0f (%+.0f) | trips %d (pre-end %d) first: %s | wzr mask %x reason %u, lock %.2f h dwell-lock %.2f h stretch %.2f h gate %.2f h fix %.2f h, spread %.0f C | rt %d held %d/%d s |",
           name, tag, r->tripped ? "RUN ENDED BY A TRIP (acted on)" : (r->ok ? "finished" : "DID NOT FINISH"), (base && !r->injected) ? " (NOT INJECTED)" : "", r->end_h, r->plan_h, r->off[0], r->off[1], r->off[2], r->peak[0], r->peak[1], r->peak[2], r->peak[0] > r->peak[1] ? (r->peak[0] > r->peak[2] ? r->peak[0] - pkplan : r->peak[2] - pkplan) : (r->peak[1] > r->peak[2] ? r->peak[1] - pkplan : r->peak[2] - pkplan),
           r->ntrips, r->ntrips_pre, r->first, r->wzr_mask, r->wzr_reason, r->lock_h, r->dlock_h, r->stretch_h, r->arr_h, r->t_fix_h, r->spread, r->rt, r->held, r->held_s);
    if (r->abort_t_h >= 0.0) printf(" AT ABORT (first trip, heat off): %.2f h, true S %.0f / %.0f / %.0f C (5 min row); the hours, cone and peak columns of this row are COUNT MODE, i.e. what the row reaches IF THE TRIP DID NOT HAPPEN |", r->abort_t_h, r->abort_s[0], r->abort_s[1], r->abort_s[2]);
    if (base) printf(" cone vs undisturbed %+.2f / %+.2f / %+.2f |", r->off[0] - base->off[0], r->off[1] - base->off[1], r->off[2] - base->off[2]);
    printf("\n");
    fflush(stdout);
}
static void part_rehearse(void)
{
    const char *ve = getenv("KILN_OWNERREAL_VARIANTS");
    const char *rows = getenv("KILN_REH_ROWS") ? getenv("KILN_REH_ROWS") : "B,C";
    static const char *const vn[6] = {"nominal", "fast", "slow", "ownerkiln", "ownerkiln2", "ownerkiln3"};
    const int v = ve ? atoi(ve) : 0;
    s_max_ramp = s_max_ramp_env > 0.0f ? s_max_ramp_env : 300.0f;
    printf("\n## rehearsal: variant %s, KILN_TUBE_CTOT=%s, CT path %s\n", vn[v], getenv("KILN_TUBE_CTOT") ? getenv("KILN_TUBE_CTOT") : "(preset 22000)", getenv("KILN_TUBE_CT") ? "on" : "off");
    const wt_gain_t *g = wt_gains(v, 0.0f);
    if (!g) { printf("no accepted gains: no firings\n"); return; }
    /* sim_realexec input (docs/sim/REALEXEC_HARNESS.md): the accepted gains and stored model of this plant, zone order bottom/mid/top (sim and executor index 0/1/2) */
    printf("RXPLANT variant %d ctot %s ct %d maxramp %.0f\n", v, getenv("KILN_TUBE_CTOT") ? getenv("KILN_TUBE_CTOT") : "22000", getenv("KILN_TUBE_CT") ? 1 : 0, (double)s_max_ramp);
    for (int z = 0; z < s_nzs; z++) {
        const sfe_zone_t *q = &g->z[z];
        const zone_cfg_t *f = &g->fz[z];
        printf("RXZ %d kp %.9g ki %.9g kd %.9g dtau %.9g b %.9g range %.9g derive %d ffon %d k %.9g tau %.9g dead %.9g fzon %d fit_t %.9g fit_a %.9g lsrc %d alpha %.9g beta %.9g tamb %.9g tlo %.9g thi %.9g\n", z, (double)q->pid.kp, (double)q->pid.ki,
               (double)q->pid.kd, (double)q->pid.d_filter_tau_s, (double)q->pid.b, (double)q->pid.pid_range_c, (int)q->derive_range, (int)q->ff_enabled, (double)q->ff_k_dc, (double)q->ff_tau_s, (double)q->ff_dead_time_s, (int)g->fz_on,
               (double)f->model_fit_temp_c, (double)f->model_fit_ambient_c, (int)f->loss_source, (double)f->loss_alpha, (double)f->loss_beta, (double)f->loss_t_amb_c, (double)f->loss_t_lo_c, (double)f->loss_t_hi_c);
    }
    for (int z = 0; z < s_nzs; z++) { const az_result_t *ar = &s_at_out[2].o.res[z]; printf("A-detail zone %d: w %.3f ku %.4f kp %.4f tl_kp %.4f flags 0x%X\n", z, (double)ar->w, (double)ar->ku, (double)ar->kp, (double)ar->w * (double)ar->ku / 2.2, (unsigned)ar->flags); }
    {   /* the engine's start warning for this run's own estimate */
        const at_out_t *a = &s_at_out[2];
        char wb[320];
        const bool w = autotune_az_start_warning((float)a->o.est_first, wb, sizeof wb);
        printf("start warning for the engine estimate %.2f h: %s\n", (double)a->o.est_first / 3600.0, w ? wb : "(none)");
    }
    static reh_prof_t P[32];
    int np = 0;
    for (int fi = 0; fi < 3; fi++) {
        float pk, rate; const char *lab;
        sfe_seg_t seg[8];
        const int ns = wt_plain(fi, &pk, seg, &rate, &lab);
        reh_prof_t *p = &P[np++];
        p->name = fi == 0 ? "plain cone 04 (60 C/h to 90, 1 h, 150 C/h, hold 0)" : (fi == 1 ? "plain cone 6 (150 C/h, hold 0)" : "plain cone 10 (80 to 120, 1 h, 100 C/h, hold 0)");
        p->label = lab, p->n = ns;
        memcpy(p->s, seg, sizeof(sfe_seg_t) * (size_t)ns);
    }
    for (size_t k = 0; k < sizeof(k_wt_prof) / sizeof(k_wt_prof[0]); k++) { reh_prof_t *p = &P[np++]; p->name = k_wt_prof[k].code, p->label = k_wt_prof[k].label, p->n = k_wt_prof[k].n; memcpy(p->s, k_wt_prof[k].s, sizeof(p->s)); }
    for (int fi = 0; fi < 3; fi++) {   /* the same three with a designed peak and a 10 min hold (a real peak hold to inject into) */
        reh_prof_t *p = &P[np++];
        const char *lab = fi == 0 ? "04" : (fi == 1 ? "6" : "10");
        float pk;
        p->name = fi == 0 ? "h10 cone 04" : (fi == 1 ? "h10 cone 6" : "h10 cone 10"), p->label = lab;
        if (fi == 0) {
            pk = (float)design_peak(cone_index("04"), 10.0);
            p->s[0] = (sfe_seg_t){60.0f, 90.0f, 3600.0f}, p->s[1] = (sfe_seg_t){150.0f, pk - 100.0f, 0.0f}, p->s[2] = (sfe_seg_t){60.0f, pk, 600.0f}, p->n = 3;
        } else {
            p->n = sched_cone(lab, fi == 2, fi == 2 ? 100.0f : 150.0f, 1, &pk, p->s);
        }
    }
    { reh_prof_t *p = &P[np++]; p->name = "DRY6 (cone 6, 120 C drying hold 1 h at full rate (500 C/h) first, then 150 C/h to 1222 C)"; p->label = "6"; p->n = 2; p->s[0] = (sfe_seg_t){500.0f, 120.0f, 3600.0f}; p->s[1] = (sfe_seg_t){150.0f, 1222.0f, 0.0f}; }
    {   /* endrule3 (test code only): KILN_REH_BUILTIN=C6DHSC,QICA,... appends those built-in profiles, read as text from profiles_builtin_table.inc (0 C/h drops and cools stay 0, as production),
         * so the RXPROF lines name them for sim_realexec. KILN_REH_RXONLY=1 prints the RXPROF lines and skips the hand mirror's firings. */
        const char *be = getenv("KILN_REH_BUILTIN");
        static char s_bi_name[8][48], s_bi_label[8][8];
        int nb = 0;
        if (be && *be) {
            char path[512];
            snprintf(path, sizeof path, "%s", __FILE__);
            char *sl = strrchr(path, '\\'); char *sl2 = strrchr(path, '/'); if (sl2 > sl) sl = sl2;
            if (sl) { snprintf(sl + 1, sizeof path - (size_t)(sl + 1 - path), "../drivers/persist/profiles_builtin_table.inc"); }
            FILE *fp = fopen(path, "rb");
            if (!fp) printf("KILN_REH_BUILTIN: cannot open %s\n", path);
            else {
                fseek(fp, 0, SEEK_END); const long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
                char *txt = (char *)calloc((size_t)sz + 1, 1);
                if (txt && fread(txt, 1, (size_t)sz, fp) == (size_t)sz) {
                    char list[512]; snprintf(list, sizeof list, "%s", be);
                    for (char *tok = strtok(list, ","); tok && nb < 8 && np < 32; tok = strtok(NULL, ",")) {
                        char key[80]; snprintf(key, sizeof key, ".code = \"%s\"", tok);
                        char *p = strstr(txt, key);
                        if (!p) { printf("KILN_REH_BUILTIN: %s not in the table\n", tok); continue; }
                        char *end = strstr(p + 8, ".code = \"");
                        reh_prof_t *q = &P[np++];
                        memset(q, 0, sizeof *q);
                        int cone = 6; char *cp = strstr(p, ".cone = ");
                        if (cp && (!end || cp < end) && strncmp(cp + 8, "PROFILES_BUILTIN_CONE_UNRATED", 29) != 0) cone = atoi(cp + 8);
                        if (cone < 0) snprintf(s_bi_label[nb], sizeof s_bi_label[nb], "0%d", -cone); else snprintf(s_bi_label[nb], sizeof s_bi_label[nb], "%d", cone);
                        snprintf(s_bi_name[nb], sizeof s_bi_name[nb], "BI %s", tok);
                        q->name = s_bi_name[nb], q->label = s_bi_label[nb];
                        for (char *sp = p; (sp = strstr(sp, ".target_c = ")) != NULL && (!end || sp < end) && q->n < 8; sp += 10) {
                            float tc = 0.0f, rate = 0.0f; unsigned dw = 0;
                            if (sscanf(sp, ".target_c = %ff, .ramp_c_per_hr = %ff, .dwell_min = %u", &tc, &rate, &dw) == 3) { q->s[q->n] = (sfe_seg_t){rate, tc, (float)dw * 60.0f}; q->n++; }
                        }
                        nb++;
                    }
                }
                free(txt); fclose(fp);
            }
        }
    }
    if (strstr(rows, "B")) {
        printf("\n### B: firings with this run's gains (shipped weak-zone rule, production 1 s dwell at a hold-0 peak, guards counted not acted on)\n");
        printf("| profile | - | outcome | hours run / plan | cone S at end of hold, vs plan, bot/mid/top (local cones of the plan's firing cone) | peak true S bot/mid/top (peak minus plan peak, worst zone) | trips | weak-zone executor state | reading dropouts |\n|---|---|---|---|---|---|---|---|---|\n");
        for (int i = 0; i < np; i++) {
            const char *only = getenv("KILN_REH_ONLY");
            if (only && !strstr(P[i].name, only)) continue;
            float pk = 0; for (int q = 0; q < P[i].n; q++) if (P[i].s[q].target_c > pk) pk = P[i].s[q].target_c;
            {   /* sim_realexec input: the schedule and the scoring frame reh_run uses (firing-frame cone, ln F per cone, plan F) */
                int xcq = cone_index(P[i].label);
                double lpq = 1.0;
                if (!wt_firing_frame(P[i].s, P[i].n, &xcq, &lpq)) xcq = cone_index(P[i].label), lpq = 1.0;
                printf("RXPROF %d cone %d xc %d lpc %.9g planf %.9g n %d |", i, cone_index(P[i].label), xcq, lpq, wt_plan_f(P[i].s, P[i].n, xcq), P[i].n);
                for (int q = 0; q < P[i].n; q++) printf(" %.9g %.9g %.9g", (double)P[i].s[q].rate_c_per_hr, (double)P[i].s[q].target_c, (double)P[i].s[q].hold_s);
                printf(" | %s\n", P[i].name);
            }
            if (getenv("KILN_REH_RXONLY")) continue;
            const reh_res_t r = reh_run(g, &P[i], NULL);
            reh_print(P[i].name, "B", &r, NULL, pk);
        }
    }
    if (strstr(rows, "D")) {   /* a firing on the wizard's placeholder PID (kp 0.0371, ki 0.0001, no model, no feed-forward); the start gate's own predicate zones_config_pid_is_set is isfinite(kp) && kp > 0 */
        wt_gain_t gp;
        memset(&gp, 0, sizeof gp);
        gp.variant = v, gp.have = true;
        for (int i = 0; i < NZ; i++) { sfe_bootstrap_zone(1300.0f, &gp.z[i]); gp.z[i].pid.kp = 0.0371f, gp.z[i].pid.ki = 0.0001f, gp.z[i].ff_enabled = false; }
        printf("\n### D: placeholder PID firing (start gate predicate isfinite(kp)&&kp>0 on kp 0.0371 = %d)\n", (int)(isfinite(0.0371f) && 0.0371f > 0.0f));
        printf("| profile | - | outcome | hours run / plan | cone S | peak true S | trips | state | dropouts |\n|---|---|---|---|---|---|---|---|---|\n");
        for (int i = 0; i < np; i++) {
            if (strncmp(P[i].name, "plain", 5) != 0) continue;
            float pk = 0; for (int q = 0; q < P[i].n; q++) if (P[i].s[q].target_c > pk) pk = P[i].s[q].target_c;
            const reh_res_t r = reh_run(&gp, &P[i], NULL);
            reh_print(P[i].name, "D placeholder PID", &r, NULL, pk);
        }
    }
    if (strstr(rows, "C")) {
        printf("\n### C: one reading dropout (open circuit) per row; cone effect = difference to the undisturbed row of the same profile\n");
        printf("| profile | where / zone / duration | outcome | hours run / plan | cone S | peak true S | trips | state | dropouts |\n|---|---|---|---|---|---|---|---|---|\n");
        const int cprof[3] = {1, 2 + 0, 7}; /* plain cone 6, plain cone 10, C10... replaced below */
        (void)cprof;
        for (int i = 0; i < np; i++) {
            const char *want = getenv("KILN_REH_CPROF") ? getenv("KILN_REH_CPROF") : "plain cone 6";
            if (!strstr(P[i].name, want)) continue;
            float pk = 0; for (int q = 0; q < P[i].n; q++) if (P[i].s[q].target_c > pk) pk = P[i].s[q].target_c;
            const reh_res_t base = reh_run(g, &P[i], NULL);
            reh_print(P[i].name, "undisturbed", &base, NULL, pk);
            static const long durs[5] = {5, 20, 60, 120, 300};
            for (int zi = 0; zi < 2; zi++) for (int pi = 0; pi < 2; pi++) for (int di = 0; di < 5; di++) {
                const int zone = zi == 0 ? 2 : 1;
                fault_spec_t fs = {F_TCD, zone, 600.0f, pi == 1, false, 0.0f, TCD_OPEN, 0.0f, durs[di], (uint8_t)(1u << zone), 60.0f};
                char tag[120];
                snprintf(tag, sizeof tag, "%s %s %lds", pi == 0 ? "600 C ramp" : "peak +60 s", zone == 2 ? "top" : "mid (J7)", durs[di]);
                if (getenv("KILN_REH_CROW") && !strstr(tag, getenv("KILN_REH_CROW"))) continue;
                printf("ROWSTART %s\n", tag);
                const reh_res_t r = reh_run(g, &P[i], &fs);
                reh_print(P[i].name, tag, &r, &base, pk);
            }
        }
    }
}

/* g4below row 2, default run: the slow owner_real BRTF6 firing (weak release ON, the executor's WP-WZ rule) used to abort at 5.29 h with a guard 4 drift trip of the healthy weakest zone
 * (dev: 0 / 1 / 1 trips in the three columns of the wtop table; the third column is the release alone). With the below-band relief all three columns have no guard trip. */
static void part_row2_pin(void)
{
    printf("\n## g4below row 2: slow BRTF6, weak release\n");
    int bp = -1;
    for (size_t k = 0; k < sizeof(k_wt_prof) / sizeof(k_wt_prof[0]); k++) if (!strcmp(k_wt_prof[k].code, "BRTF6")) bp = (int)k;
    wt7_case_t c = {"slow BRTF6 (g4below pin)", 2, 0.0f, NULL, -1, bp, 0, false};
    wt7_row(&c);
    TEST_CHECK(bp >= 0 && s_wt_pin_trips[0] == 0 && s_wt_pin_trips[1] == 0 && s_wt_pin_trips[2] == 0,
               "g4below: slow owner_real BRTF6 with the weak release (heating end and release alone): no guard trip, a healthy weakest zone at the rail is no drift fault (dev: guard 4 at 5.29 h)");
}

/* g4below M2 (third review): a step segment to a peak (1000 C/h to 1222 C, hold 0) on the slow owner_real kiln with its weak zone, ramp assist and the weak-zone release (WP-WZ) on, with the
 * executor's g4_no_relief input fed (production) and not fed. The leads wait at the peak for the laggard while the hold clock is frozen; their waiting is the over-heat work in cone units
 * (cone offset S, bottom / mid / top; the zone that is not the laggard reads positive) and the gate wait / lock hours. Printed, not pinned. KILN_WT_SECTIONS=8 KILN_TUBE_PART=wtop. */
static void wt_g4_m2(void)
{
    const wt_gain_t *g = wt_gains(2, 0.0f);
    printf("\n### 8. g4below M2: step segment to a peak, slow owner_real (weak zone), ramp assist + WP-WZ release on, g4_no_relief fed vs not fed\n");
    if (!g) { printf("no gains\n"); return; }
    const sfe_seg_t seg[2] = {{100.0f, 600.0f, 0.0f}, {1000.0f, 1222.0f, 0.0f}};
    wt_print_hdr();
    for (int off = 0; off < 2; off++) {
        s_g4_norelief_off = off != 0, s_owner_variant = 2, s_wt_wzr = true, s_wt_dwell0 = true;
        wt_res_t r = wt_fire(g->z, g->fz_on, g, seg, 2, cone_index("6"), 1000.0f, -1);
        wt_print(off ? "step peak, g4_no_relief NOT fed" : "step peak, g4_no_relief fed (production)", "ON", "-", &r);
        printf("  guard 4 drift trips (ESP): %d; all guard trips %d\n", s_wt_o.g.esp_by[THERMAL_GUARD_TRIP_DRIFT], r.trips);
    }
    s_g4_norelief_off = false, s_wt_wzr = false, s_owner_variant = -1;
}

/* endrule2 pins in the default run (and with KILN_TUBE_PART=wtpins): the slow variant of the three programmed-cool rows the weak-zone rule ends before the cool. About 45 s. */
static void wt_default_pins(void)
{
    static const char *const codes[3] = {"C10COOL", "C10RPL", "C10COOLIO"};
    printf("\n## endrule2 pins (slow variant; the full study is KILN_TUBE_PART=wtop)\n");
    for (int q = 0; q < 3; q++) {
        int bp = -1;
        for (size_t k = 0; k < sizeof(k_wt_prof) / sizeof(k_wt_prof[0]); k++) if (!strcmp(k_wt_prof[k].code, codes[q])) bp = (int)k;
        if (bp < 0) continue;
        char nm[64];
        snprintf(nm, sizeof(nm), "slow %s", codes[q]);
        wt7_case_t c = {nm, 2, 0.0f, NULL, -1, bp, 0, false};
        wt7_row(&c);
    }
}
/* atswrev2 pin in the default run (and with KILN_TUBE_PART=atswrev): a HEALTHY owner_real kiln whose bottom zone lags far more than the real one (first response about 400 s against 140 s in the
 * middle, slowest over middle 2.7; the real kiln is 1.6) at a test temperature above the swing-bar taper must still end its relay with the relay measured: the relay response check does not
 * end a zone that responds weakly and late (ATHIGH_STUDY.md 11; the first build's per-half test ended such zones). Slow variant, 33000 J/C, 1100 C, bottom bias 0.06. About 20 s. */
static void atswrev_default_pins(void)
{
    printf("\n## atswrev2 pin (slow variant, 33000 J/C, 1100 C, bottom bias 0.06: a healthy kiln with a very slow bottom zone)\n");
    const char *oc = getenv("KILN_TUBE_CTOT"), *ob = getenv("KILN_TUBE_BIAS"), *ot = getenv("KILN_TUBE_CT");
    tf_setenv("KILN_TUBE_CTOT", "33000");
    tf_setenv("KILN_TUBE_BIAS", "0.06,0.7161,0.9502");
    tf_setenv("KILN_TUBE_CT", "1");
    const float old_t = s_m1_t_test_c, old_ramp = s_max_ramp;
    s_m1_t_test_c = 1100.0f;
    s_max_ramp = s_max_ramp_env > 0.0f ? s_max_ramp_env : 300.0f;
    s_owner_variant = 2;
    own_defaults(SIM_OWNER_TC_TUBE);
    run_autotune(2);
    const at_out_t *a = &s_at_out[2];
    char m[260];
    snprintf(m, sizeof(m), "atswrev2: a healthy kiln with a very slow bottom zone (first response %.0f / %.0f / %.0f s) finishes its relay measured, the response check ends nothing (state %d, flags 0x%X, reason \"%.80s\")",
             (double)a->l_meas[0], (double)a->l_meas[1], (double)a->l_meas[2], (int)a->o.state, (unsigned)a->o.flags, a->o.reason);
    TEST_CHECK(a->o.state == AUTOTUNE_ENGINE_DONE && (a->o.flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u && strstr(a->o.reason, "no response") == NULL, m);
    TEST_CHECK(a->l_meas[0] > 2.0 * a->l_meas[1], "atswrev2: the pin's bottom zone really is slow (first response over twice the middle zone's)");
    s_owner_variant = -1;
    s_m1_t_test_c = old_t;
    s_max_ramp = old_ramp;
    tf_setenv("KILN_TUBE_CTOT", oc);
    tf_setenv("KILN_TUBE_BIAS", ob);
    tf_setenv("KILN_TUBE_CT", ot);
}
/* atswing2 pins (default run, with the atswrev pin): healthy kilns with a slow bottom zone finish the relay measured at every test temperature (the swing bar is 0.3 x h and the response check is armed
 * everywhere, ATCANDLE_STUDY.md 8), and a drifting thermocouple in the relay is still ended; the drift rows record the true plant peak against dev (bar 2 x h, response check only above 1000 C) as a comment. */
static const at_out_t *atsw_pin_run(const char *ctot, const char *bias, int variant, float t_test, const char *fault, const char *rlat)
{
    const char *oc = getenv("KILN_TUBE_CTOT"), *ob = getenv("KILN_TUBE_BIAS"), *ot = getenv("KILN_TUBE_CT");
    tf_setenv("KILN_TUBE_CTOT", ctot);
    tf_setenv("KILN_TUBE_BIAS", bias);
    tf_setenv("KILN_TUBE_CT", "1");
    tf_setenv("KILN_G1AT_RLFAULT", fault);
    tf_setenv("KILN_G1AT_RLAT", rlat);
    const float old_t = s_m1_t_test_c, old_ramp = s_max_ramp;
    s_m1_t_test_c = t_test;
    s_max_ramp = s_max_ramp_env > 0.0f ? s_max_ramp_env : 300.0f;
    s_owner_variant = variant;
    own_defaults(SIM_OWNER_TC_TUBE);
    run_autotune(2);
    s_owner_variant = -1;
    s_m1_t_test_c = old_t;
    s_max_ramp = old_ramp;
    tf_setenv("KILN_TUBE_CTOT", oc);
    tf_setenv("KILN_TUBE_BIAS", ob);
    tf_setenv("KILN_TUBE_CT", ot);
    tf_setenv("KILN_G1AT_RLFAULT", NULL);
    tf_setenv("KILN_G1AT_RLAT", NULL);
    return &s_at_out[2];
}
static void atsw_id_print(const char *tag, const at_out_t *a);
/* R4 (coordinator ruling 2026-12-24, review M2): the stored result against the oracle. A FULL result: Kp 0.30 to 0.70 and Ti 0.60 to 1.50 of the oracle (measured 0.37 to 0.56 and 0.76 to 1.25 over 74 runs);
 * a row that ends QUICK is pinned as a QUICK result (a G1QUICK row: low Kp, very long Ti, ratios in the note at the call). expect_kind: AUTOTUNE_AZ_RES_FULL or AUTOTUNE_AZ_RES_QUICK. */
/* the R4 ruling bounds (Kp 0.30 to 0.70, Ti 0.60 to 1.50 of the oracle): the four healthy default rows measure Kp 0.37 to 0.44 and Ti 0.99 to 1.24, well inside, so the bounds are also pinned on synthetic ratios
 * (atsw_ratio_bounds_selfcheck) or a mutated bound inside the wide margin could never fail a real row */
static bool atsw_ratio_ok(double kpr, double tir) { return kpr >= 0.30 && kpr <= 0.70 && tir >= 0.60 && tir <= 1.50; }
static void atsw_ratio_bounds_selfcheck(void)
{
    TEST_CHECK(atsw_ratio_ok(0.30, 0.60) && atsw_ratio_ok(0.70, 1.50) && atsw_ratio_ok(0.50, 1.00) && atsw_ratio_ok(0.65, 1.45) && atsw_ratio_ok(0.35, 0.65), "atswing2: R4 ratio bounds accept the edges and the inside (Kp 0.30 to 0.70, Ti 0.60 to 1.50)");
    TEST_CHECK(!atsw_ratio_ok(0.29, 1.00) && !atsw_ratio_ok(0.71, 1.00) && !atsw_ratio_ok(0.50, 0.59) && !atsw_ratio_ok(0.50, 1.51), "atswing2: R4 ratio bounds refuse a value just outside each edge");
}
static void atsw_pin_healthy(const char *what, const char *ctot, const char *bias, float t_test, unsigned expect_kind)
{
    const at_out_t *a = atsw_pin_run(ctot, bias, 2, t_test, NULL, NULL);
    char m[400];
    snprintf(m, sizeof(m), "atswing2: %s, %.0f C: a healthy kiln finishes its relay measured (state %d, flags 0x%X, reason \"%.80s\")", what, (double)t_test, (int)a->o.state, (unsigned)a->o.flags, a->o.reason);
    TEST_CHECK(a->o.state == AUTOTUNE_ENGINE_DONE && (a->o.flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u, m);
    atsw_id_print(what, a);
    for (int z = 0; z < s_nzs; z++) {
        const az_result_t *r = &a->o.res[z];
        const double kpr = a->o.kp_or[z] > 0.0 ? (double)r->kp / a->o.kp_or[z] : 0.0, tir = a->o.ti_or[z] > 0.0 ? (double)r->ti_s / a->o.ti_or[z] : 0.0;
        snprintf(m, sizeof(m), "atswing2: %s, %.0f C, zone %d: the stored result is kind %u (kind %u, Kp %.2f and Ti %.2f of the oracle)", what, (double)t_test, z, expect_kind, (unsigned)r->kind, kpr, tir);
        TEST_CHECK((unsigned)r->kind == expect_kind, m);
        if (expect_kind == AUTOTUNE_AZ_RES_FULL) {
            snprintf(m, sizeof(m), "atswing2: %s, %.0f C, zone %d: stored Kp %.2f of the oracle (0.30 to 0.70) and Ti %.2f (0.60 to 1.50)", what, (double)t_test, z, kpr, tir);
            TEST_CHECK(atsw_ratio_ok(kpr, tir), m);
        }
    }
}
/* dev_peak: the true plant peak (C) of the same row on dev (measured, atswing2_dr_dev_*.csv.gz); the candidate may end it later and hotter, by no more than 10 C (coordinator ruling 2026-12-24) */
static void atsw_pin_drift(const char *what, float t_test, const char *rate, float dev_peak)
{
    char f[32];
    snprintf(f, sizeof(f), "drift:0:%s", rate);
    const at_out_t *a = atsw_pin_run(NULL, NULL, 0, t_test, f, "300");
    float pk = 0.0f;
    for (int z = 0; z < 3; z++) if (s_g1at.true_peak[z] > pk) pk = s_g1at.true_peak[z];
    char m[300];
    snprintf(m, sizeof(m), "atswing2: %s, %.0f C: a drifting reading is ended, not DONE (state %d, reason \"%.70s\")", what, (double)t_test, (int)a->o.state, a->o.reason);
    TEST_CHECK(a->o.state != AUTOTUNE_ENGINE_DONE && (a->o.flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) == 0u, m);
    snprintf(m, sizeof(m), "atswing2: %s, %.0f C: true peak %.0f C is at most 10 C over dev's %.0f C", what, (double)t_test, (double)pk, (double)dev_peak);
    TEST_CHECK(pk <= dev_peak + 10.0f, m);
}
/* M4 (Opus review): a dead element on a zone whose live reading is NOISY, at the default 910 C test level, must still end the autotune with no stored result, and the pin names the check that ended it
 * (the bar is only 0.3 x h now: a noisy reading swings far more than that, so the swing guard cannot be the one; the relay response check or the drift check is). noise: the reading noise (1 sigma, C) of the plant. */
static void atsw_pin_dead_noisy(float noise_c, const char *want_check)
{
    const float old_noise = s_noise_c;
    s_noise_c = noise_c;
    const at_out_t *a = atsw_pin_run(NULL, NULL, 0, 910.0f, "dead:0", "300");
    s_noise_c = old_noise;
    char m[400];
    snprintf(m, sizeof(m), "atswing2: dead element, reading noise %.1f C, 910 C: ended with no stored result (state %d, flags 0x%X)", (double)noise_c, (int)a->o.state, (unsigned)a->o.flags);
    TEST_CHECK(a->o.state != AUTOTUNE_ENGINE_DONE && (a->o.flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) == 0u, m);
    /* the reason carries unit marker bytes (unit_text.h) in front of each C: compare the plain text a log shows */
    char plain[sizeof(a->o.reason) + 1u];
    size_t n = 0;
    for (const char *s = a->o.reason; *s != '\0' && n < sizeof(plain) - 1u; s++) if ((unsigned char)*s >= 0x20u) plain[n++] = *s;
    plain[n] = '\0';
    snprintf(m, sizeof(m), "atswing2: dead element, reading noise %.1f C, 910 C: ended by the \"%s\" check (reason \"%.90s\")", (double)noise_c, want_check, plain);
    TEST_CHECK(strstr(plain, want_check) != NULL, m);
}
static void atswing_default_pins(void)
{
    printf("\n## atswing2 pins (healthy slow-bottom kilns finish; drifting thermocouples are ended)\n");
    atsw_ratio_bounds_selfcheck();
    atsw_pin_healthy("33000 J/C, bottom bias 0.03", "33000", "0.03,0.7161,0.9502", 1100.0f, AUTOTUNE_AZ_RES_FULL);
    atsw_pin_healthy("33000 J/C, bottom bias 0.045", "33000", "0.045,0.7161,0.9502", 1100.0f, AUTOTUNE_AZ_RES_FULL);
    atsw_pin_healthy("33000 J/C, bottom bias 0.06", "33000", "0.06,0.7161,0.9502", 1000.0f, AUTOTUNE_AZ_RES_FULL);
    atsw_pin_healthy("22000 J/C, bottom bias 0.06", "22000", "0.06,0.7161,0.9502", 1222.0f, AUTOTUNE_AZ_RES_FULL);
    /* drift rows (variant 0, zone 0, 300 s into the relay): dev's peak 928 (910 C, -0.3 C/min), 1020 (1000 C, 0.2), 1212 (1200 C, 0.2): the candidate's 929, 1023, 1219 */
    atsw_pin_drift("drift -0.3 C/min", 910.0f, "-0.3", 928.0f);
    atsw_pin_drift("drift 0.2 C/min", 1000.0f, "0.2", 1020.0f);
    atsw_pin_drift("drift 0.2 C/min", 1200.0f, "0.2", 1212.0f);
    atsw_pin_dead_noisy(1.0f, "no response to heater switching"); /* the relay response check (measured 2026-12-24) */
    atsw_pin_dead_noisy(2.0f, "drifted >25C from setpoint"); /* the drift check: the noisier reading wanders further and is caught there */
}
/* RLDEAD pins (docs/sim/G1SLOW_STUDY.md section 13, item 6): a heating element that dies in the relay phase must not leave a result that can be stored. Rows of the study (owner_real kilns, 910 C, the wizard's settings,
 * fault 'dead:<zone>' at <rlat> s into the relay phase): fast kiln zone 1 at 1203 s (526 s before the end on stock: four settled cycles complete, a FULL result before the rule), nominal zone 3 at 1809 s (the stored
 * Kp fell to a third), without the current sensor (KILN_M1_CT=0: the reading alone) and with it; own3 zone 2 without one
 * at 900 s (its gains would be doubled; the one own3 row here, that plant takes about ten times as long to run). Healthy rows that must keep their result: a sensor that
 * reads 0 A in the whole run, and a reading that drops 8 C once and stays there (the owner kiln's top thermocouple steps by 5 to 8 C). expect_done: the run must end
 * DONE with every zone's result FULL or SKIPPED (a healthy row); otherwise it must end not DONE with the zone named and "no result" in the reason. */
static void rldead_pin(const char *what, int variant, const char *fault, const char *rlat, bool ct, bool expect_done, const char *want)
{
    tf_setenv("KILN_M1_CT", ct ? NULL : "0");
    const at_out_t *a = atsw_pin_run(NULL, NULL, variant, 910.0f, fault, rlat);
    tf_setenv("KILN_M1_CT", NULL);
    char plain[sizeof(a->o.reason) + 1u], m[420];
    size_t n = 0;
    for (const char *q = a->o.reason; *q != '\0' && n < sizeof(plain) - 1u; q++) if ((unsigned char)*q >= 0x20u) plain[n++] = *q;
    plain[n] = '\0';
    if (expect_done) {
        bool kept = true;
        for (int z = 0; z < s_nzs; z++) kept = kept && (a->o.res[z].kind == AUTOTUNE_AZ_RES_FULL || a->o.res[z].kind == AUTOTUNE_AZ_RES_SKIPPED);
        snprintf(m, sizeof(m), "rldead: %s: finishes DONE with every zone's result kept (state %d, flags 0x%X, reason \"%.70s\")", what, (int)a->o.state, (unsigned)a->o.flags, plain);
        TEST_CHECK(a->o.state == AUTOTUNE_ENGINE_DONE && (a->o.flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u && kept, m);
    } else {
        snprintf(m, sizeof(m), "rldead: %s: ends with no result, naming \"%s\" (state %d, flags 0x%X, reason \"%.90s\")", what, want, (int)a->o.state, (unsigned)a->o.flags, plain);
        TEST_CHECK(a->o.state != AUTOTUNE_ENGINE_DONE && (a->o.flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) == 0u && strstr(plain, want) != NULL && strstr(plain, "no result") != NULL, m);
    }
}
static void rldead_default_pins(void)
{
    printf("\n## rldead pins (a dead element in the relay phase leaves no storable result; healthy kilns keep theirs)\n");
    rldead_pin("fast kiln, healthy", 1, NULL, NULL, true, true, NULL);
    rldead_pin("nominal kiln, healthy", 0, NULL, NULL, true, true, NULL);
    tf_setenv("KILN_M1_CT_BLIND", "0");
    rldead_pin("fast kiln, healthy, zone 1's current sensor never worked", 1, NULL, NULL, true, true, NULL);
    tf_setenv("KILN_M1_CT_BLIND", NULL);
    rldead_pin("fast kiln, healthy, zone 1's reading drops 8 C once, 1031 s into the relay", 1, "step:0:8", "1031", true, true, NULL);
    rldead_pin("fast kiln, zone 1 dead 1203 s into the relay, reading only", 1, "dead:0:0", "1203", false, false, "zone 1: element weak or dead");
    rldead_pin("fast kiln, zone 1 dead 1203 s into the relay, with the sensor", 1, "dead:0:0", "1203", true, false, "zone 1: element weak or dead");
    rldead_pin("nominal kiln, zone 3 dead 1809 s into the relay, reading only", 0, "dead:2:0", "1809", false, false, "zone 3: element weak or dead");
    rldead_pin("fast kiln, zone 2 dead 300 s into the relay (the relay limit ends it on stock, a Quick result), with the sensor", 1, "dead:1:0", "300", true, false, "zone 2: element weak or dead");
    rldead_pin("own3 kiln, zone 2 dead 900 s into the relay, reading only (stored gains were twice the healthy ones)", 5, "dead:1:0", "900", false, false, "zone 2: element weak or dead");
}
/* atswing2 round 2 (default off, KILN_TUBE_IDDUMP=1 for the five study plants, always in the atswmat rows): one ATSWID line per zone with the stored result next to the truth the harness already computes
 * (m1_truth_gains: oracle Kp / Ti, true own dead time; the true Tu is ti_or / 2.2): kind (1 FULL, 2 QUICK), Kp, Ti, L, the relay Tu (FULL only), the same run's no-relay (dwell tangent) SIMC gains and tangent L. */
static void atsw_id_print(const char *tag, const at_out_t *a)
{
    if (a->o.state != AUTOTUNE_ENGINE_DONE) { printf("ATSWID %s not-done state %d\n", tag, (int)a->o.state); return; }
    for (int z = 0; z < s_nzs; z++) {
        const az_result_t *r = &a->o.res[z];
        printf("ATSWID %s z%d kind %d flags 0x%X kp %.5f kpor %.5f ti %.1f tior %.1f L %.1f Ltrue %.1f tu %.1f tutrue %.1f shkp %.5f shti %.1f tanl %.1f luse %.1f\n", tag, z, (int)r->kind, (unsigned)r->flags,
               (double)r->kp, a->o.kp_or[z], (double)r->ti_s, a->o.ti_or[z], (double)r->l_s, a->o.l_true[z], (double)r->tu_s, a->o.ti_or[z] / 2.2, (double)r->shadow_kp, (double)r->shadow_ti_s, (double)r->tan_l_s, (double)r->l_use_s);
    }
}
/* TEMP atcrelay study: KILN_TUBE_PART=atswmat KILN_ATSW_ROWS="ctot:bias:variant:ttest;..." (empty ctot/bias = unset) */
static void atswmat_part(void)
{
    const char *rows = getenv("KILN_ATSW_ROWS");
    if (!rows) return;
    char buf[2048];
    snprintf(buf, sizeof(buf), "%s", rows);
    for (char *sv = NULL, *row = strtok_s(buf, ";", &sv); row; row = strtok_s(NULL, ";", &sv)) {
        char ctot[32] = "", bias[64] = "", var[8] = "2", tt[16] = "1100";
        char *f[4] = {ctot, bias, var, tt};
        const size_t cap[4] = {32, 64, 8, 16};
        const char *c = row;
        for (int i = 0; i < 4; i++) {
            size_t n = 0;
            while (*c && *c != ':') { if (n + 1 < cap[i]) f[i][n++] = *c; c++; }
            f[i][n] = 0;
            if (*c == ':') c++;
        }
        fprintf(stderr, "RLDBG row %s\n", row);
        const char *oc = getenv("KILN_TUBE_CTOT"), *ob = getenv("KILN_TUBE_BIAS"), *ot = getenv("KILN_TUBE_CT");
        tf_setenv("KILN_TUBE_CTOT", ctot[0] ? ctot : NULL);
        tf_setenv("KILN_TUBE_BIAS", bias[0] ? bias : NULL);
        tf_setenv("KILN_TUBE_CT", "1");
        const float old_t = s_m1_t_test_c, old_ramp = s_max_ramp;
        s_m1_t_test_c = (float)atof(tt);
        s_max_ramp = s_max_ramp_env > 0.0f ? s_max_ramp_env : 300.0f;
        s_owner_variant = atoi(var);
        own_defaults(SIM_OWNER_TC_TUBE);
        run_autotune(2);
        const at_out_t *a = &s_at_out[2];
        printf("ATSWMAT %s: first %.0f/%.0f/%.0f state %d flags 0x%X reason \"%.90s\"\n", row, (double)a->l_meas[0], (double)a->l_meas[1], (double)a->l_meas[2], (int)a->o.state, (unsigned)a->o.flags, a->o.reason);
        atsw_id_print(row, a);
        s_owner_variant = -1;
        s_m1_t_test_c = old_t;
        s_max_ramp = old_ramp;
        tf_setenv("KILN_TUBE_CTOT", oc);
        tf_setenv("KILN_TUBE_BIAS", ob);
        tf_setenv("KILN_TUBE_CT", ot);
    }
}
static void part_wtop(void)
{
    const char *se = getenv("KILN_WT_SECTIONS");
    #define WT_SEC(c) (!se || strchr(se, c))
    static const char *const vn[3] = {"nominal", "fast", "slow"};
    printf("\n## weaktop study (owner_real, wizard settings autotune gains, ramp assist + dwell lock on; wzr = the executor's WP-WZ weak-zone release)\n");
    if (WT_SEC('1')) {
        printf("\n### 1. cone 10, hold 0 (the rehearsal's schedule: 80 C/h to 120, 1 h, 100 C/h to peak-100, 60 C/h to 1285), slow variant\n");
        const wt_gain_t *gs[2] = {wt_gains(2, 0.0f), wt_good()};
        static const char *const gn[2] = {"slow's own autotune gains", "nominal FULL gains"};
        wt_print_hdr();
        for (int gi = 0; gi < 2; gi++) {
            if (!gs[gi]) continue;
            float pk, rate; const char *lab; sfe_seg_t seg[8];
            int ns = wt_plain(2, &pk, seg, &rate, &lab);
            for (int d0 = 0; d0 < 2; d0++) for (int w = 0; w < 2; w++) {
                s_owner_variant = 2, s_wt_wzr = w, s_wt_dwell0 = d0;
                char nm[120]; snprintf(nm, sizeof(nm), "slow cone 10, %s, %s", gn[gi], d0 ? "1 s dwell at the peak (production)" : "no dwell phase (rehearsal harness)");
                wt_res_t r = wt_fire(gs[gi]->z, gs[gi]->fz_on, gs[gi], seg, ns, cone_index(lab), rate, -1);
                wt_print(nm, w ? "ON" : "off", "-", &r);
                if (gi == 0 && (w == 0 || d0 == 1)) {
                    printf("(timeline of the row above: setpoint reached the final target at %.2f h, end of hold %.2f h, stretch_max_gap %.1f C)\n", s_wt_o.t_sp_final / 3600.0, r.t_end_h, (double)s_wt_o.r.stretch_max_gap_c);
                    wt_timeline(r.t_end_h - 3.0, r.t_end_h + 0.01);
                }
            }
        }
        s_wt_wzr = false, s_wt_dwell0 = true, s_owner_variant = -1;
    }
    if (WT_SEC('2')) {
        printf("\n### 2. firmware catalogue profiles (scored against the chart cone at the rate of the ramp that reaches the peak), plain schedules for comparison, wzr off / ON\n");
        wt_print_hdr();
        for (int v = 0; v < 3; v++) {
            const wt_gain_t *g = wt_good();
            if (!g) continue;
            for (int w = 0; w < 2; w++) {
                s_wt_wzr = w;
                s_owner_variant = v;
                for (int fi = 0; fi < 3; fi++) {
                    float pk, rate; const char *lab; sfe_seg_t seg[8];
                    int ns = wt_plain(fi, &pk, seg, &rate, &lab);
                    char nm[96]; snprintf(nm, sizeof(nm), "%s plain cone %s", vn[v], lab);
                    wt_res_t r = wt_fire(g->z, g->fz_on, g, seg, ns, cone_index(lab), rate, -1);
                    wt_print(nm, w ? "ON" : "off", "-", &r);
                }
                for (size_t k = 0; k < sizeof(k_wt_prof) / sizeof(k_wt_prof[0]); k++) {
                    const wt_prof_t *p = &k_wt_prof[k];
                    float rate = p->s[0].rate_c_per_hr;
                    int pks = 0;
                    for (int q = 0; q < p->n; q++) if (p->s[q].target_c > p->s[pks].target_c) pks = q;
                    rate = p->s[pks].rate_c_per_hr;
                    char nm[96]; snprintf(nm, sizeof(nm), "%s %s", vn[v], p->code);
                    wt_res_t r = wt_fire(g->z, g->fz_on, g, p->s, p->n, cone_index(p->label), rate, -1);
                    wt_print(nm, w ? "ON" : "off", "-", &r);
                    if (getenv("KILN_WT_TL") && !strcmp(getenv("KILN_WT_TL"), nm)) wt_timeline(r.t_end_h - 3.0, r.t_end_h + 0.01);
                }
            }
        }
        s_wt_wzr = false, s_owner_variant = -1;
    }
    if (WT_SEC('3')) {
        printf("\n### 3. sensitivity, cone 10 plain (hold 0): Top element power as a fraction of Mid's (own autotune per row), wzr off / ON\n");
        wt_print_hdr();
        static const struct { int v; float ratio; } cs[] = {{2, 1.0f}, {2, 0.0f}, {0, 1.0f}, {0, 0.90f}, {0, 0.85f}, {0, 0.80f}, {0, 0.75f}, {1, 0.80f}, {1, 0.75f}};
        for (size_t c = 0; c < sizeof(cs) / sizeof(cs[0]); c++) {
            const wt_gain_t *g = wt_good();
            if (!g) { printf("| %s top %.2f | no accepted gains | | | | | | | | | |\n", vn[cs[c].v], (double)cs[c].ratio); continue; }
            for (int w = 0; w < 2; w++) {
                float pk, rate; const char *lab; sfe_seg_t seg[8];
                int ns = wt_plain(2, &pk, seg, &rate, &lab);
                s_wt_wzr = w, s_owner_variant = cs[c].v, s_wt_top_ratio = cs[c].ratio;
                char nm[96]; snprintf(nm, sizeof(nm), "%s top x%.2f%s", vn[cs[c].v], (double)cs[c].ratio, cs[c].ratio == 0.0f ? " (owner 0.855)" : "");
                wt_res_t r = wt_fire(g->z, g->fz_on, g, seg, ns, cone_index(lab), rate, -1);
                wt_print(nm, w ? "ON" : "off", "-", &r);
                s_wt_top_ratio = 0.0f;
            }
        }
        s_wt_wzr = false, s_owner_variant = -1;
        printf("\nstock presets, one element at 0.85 power (bootstrap gains, as part_weak), cone 10 plain hold 0; weak zone = top (2) / bottom (0)\n");
        wt_print_hdr();
        static const char *const pn[] = {"size_3h_3z", "size_6h_3z"};
        for (int pi = 0; pi < 2; pi++) for (int wz = 2; wz >= 0; wz -= 2) for (int w = 0; w < 2; w++) {
            float pk, rate; const char *lab; sfe_seg_t seg[8];
            int ns = wt_plain(2, &pk, seg, &rate, &lab);
            sfe_zone_t z[SFE_MAX_ZONES];
            for (int i = 0; i < NZ; i++) sfe_bootstrap_zone(pk, &z[i]);
            s_preset_name = pn[pi], s_weak_zone = wz, s_weak_frac = 0.85f, s_wt_wzr = w;
            char nm[96]; snprintf(nm, sizeof(nm), "%s weak z%d x0.85", pn[pi], wz);
            wt_res_t r = wt_fire(z, false, NULL, seg, ns, cone_index(lab), rate, -1);
            wt_print(nm, w ? "ON" : "off", "-", &r);
            s_preset_name = NULL, s_weak_zone = -1, s_wt_wzr = false;
        }
    }
    if (WT_SEC('7')) { wt7_all(); wt_fault_pins(); }
    if (se && strchr(se, '8')) wt_g4_m2(); /* only when asked: KILN_WT_SECTIONS=8 */
    #undef WT_SEC
}

int main(void)
{
    SIM_PLANT_ASSERT_ABI_FRESH();
    s_verbose = getenv("KILN_TUBE_VERBOSE") != NULL;
    { const char *oe = getenv("KILN_TUBE_OWNER"); if (oe) s_owner_variant = !strcmp(oe, "real_fast") ? 1 : (!strcmp(oe, "real_slow") ? 2 : (!strcmp(oe, "real") ? 0 : -1)); }
    s_at_raw = getenv("KILN_TUBE_AT_RAW") != NULL;
    s_m1_t_test_c = 0.0f; /* the study runs the engine's own default T_test (0.70 x the kiln max) */
    if (getenv("KILN_TUBE_TTEST")) s_m1_t_test_c = (float)atof(getenv("KILN_TUBE_TTEST")); /* explicit T_test for the owner_real part (0.85 x 1300 = 1105 reproduces the old default) */
    if (getenv("KILN_TUBE_MAXRAMP")) s_max_ramp_env = (float)atof(getenv("KILN_TUBE_MAXRAMP"));
    if (getenv("KILN_G4_DUMP")) sscanf(getenv("KILN_G4_DUMP"), "%lf,%lf", &s_g4d_t0, &s_g4d_t1);
    if (getenv("KILN_TUBE_DUMP")) sscanf(getenv("KILN_TUBE_DUMP"), "%lf,%lf", &s_dump_t0, &s_dump_t1);
    if (getenv("KILN_TUBE_SCHED_CAP")) s_sched_cap = atof(getenv("KILN_TUBE_SCHED_CAP"));
    if (getenv("KILN_TUBE_RELAYCAP")) s_m1_cap = (unsigned)atoi(getenv("KILN_TUBE_RELAYCAP")); /* atswrev2 fix round: max simultaneous relays for the autotune relay (0 = unlimited, the default): the load cap regime */
    if (getenv("KILN_TUBE_CTDECAY")) s_ct_decay_s = (float)atof(getenv("KILN_TUBE_CTDECAY"));
    if (getenv("KILN_TUBE_MARGIN")) s_margin_mode = atoi(getenv("KILN_TUBE_MARGIN"));
    if (getenv("KILN_TUBE_MLOOK")) s_margin_look_s = (float)atof(getenv("KILN_TUBE_MLOOK"));
    if (getenv("KILN_TUBE_MCAP")) s_margin_cap_c = (float)atof(getenv("KILN_TUBE_MCAP"));
    if (getenv("KILN_TUBE_G3COLD")) s_g3_cold_s = (float)atof(getenv("KILN_TUBE_G3COLD"));
    if (getenv("KILN_TUBE_G3K")) s_g3k = (float)atof(getenv("KILN_TUBE_G3K"));
    if (getenv("KILN_TUBE_NOISE")) s_noise_c = (float)atof(getenv("KILN_TUBE_NOISE"));
    if (getenv("KILN_TUBE_COOL_C_PER_H")) s_cool_c_h = atof(getenv("KILN_TUBE_COOL_C_PER_H"));
    s_sched_legacy = getenv("KILN_TUBE_SCHED_LEGACY") != NULL;
    if (getenv("KILN_TUBE_TCD_HOLD")) s_tcd_hold = atoi(getenv("KILN_TUBE_TCD_HOLD")) != 0;
    {
        double ec = 1.0, eh = 1.0;
        const char *e = getenv("KILN_TUBE_SCHED_ERR"); /* "cold,hot" multipliers on the schedule's two measured points */
        if (e) sscanf(e, "%lf,%lf", &ec, &eh);
        sched_points_from_truth(ec, eh);
    }
    printf("# sim_tube_study (docs/sim/TUBE_LAG_STUDY.md)\n");
    printf("tau(T) schedule points: %.0f C -> %.0f s, %.0f C -> %.0f s\n", s_sch_t1, s_sch_tau1, s_sch_t2, s_sch_tau2);
    if (part_on("tau")) part_tau();
    bool need_fr = getenv("KILN_TUBE_PART") && strstr(getenv("KILN_TUBE_PART"), "fr") && !strstr(getenv("KILN_TUBE_PART"), "frcal");
    ftc_env();
    bool need_at = part_explicit("frozentc") || part_explicit("tcdrop") || part_explicit("tcdflap") || part_explicit("tcdpins") || part_explicit("tubefloor") || part_explicit("blindtc") || part_explicit("g1quick") || part_on("at") || need_fr || part_on("guards") || part_on("cones") || part_on("low") || part_on("lead") || part_on("faults") || part_on("s1") || part_on("g3") || part_on("g4ct") || part_explicit("g1quick");
    if (getenv("KILN_G1Q_TRACE")) s_g1q_trace = atol(getenv("KILN_G1Q_TRACE"));
    if (need_at) part_at();
    if (need_at && getenv("KILN_TUBE_IDDUMP")) for (int ci = 0; ci < NCFG; ci++) atsw_id_print(k_cfgs[ci].name, &s_at_out[ci]);
    if (part_on("cones") || part_on("guards")) part_guards_cones();
    { const char *pe = getenv("KILN_TUBE_PART"); if (pe && strstr(pe, "weak")) part_weak(false); else if (part_on("weak_reduced")) part_weak(true); }
    if (part_on("low")) part_low();
    if (part_on("lead")) part_lead();
    if (part_explicit("g1quick")) part_blind_tc();
    if (part_on("faults")) part_faults();
    if (part_on("g1quick")) part_g1quick(); /* G1QUICK rows: in the default run (about 30 s) and by name */
    if (part_on("onezpin")) part_onez_pin(); /* ONEZ-PLANT pin: silent, a few simulated minutes */
    if (part_explicit("blindtc")) part_blind_tc(); /* atswing2 round 2: the blind-thermocouple rows alone (with KILN_TUBE_OWNGAINS / KILN_TUBE_GMIX) */
    if (part_on("s1")) part_s1();
    if (part_on("g3")) part_g3();
    { const char *pe = getenv("KILN_TUBE_PART"); if (pe && strstr(pe, "fr") && strcmp(pe, "all")) part_fr(); }
    { const char *pe = getenv("KILN_TUBE_PART"); if (pe && strstr(pe, "frcal")) part_frcal(); }
    if (part_explicit("tcdrop")) { part_tcdrop(); part_tcdrop_flap(); part_tcdrop_cool(); part_tcdrop_pico(); }
    if (part_explicit("tcdflap")) part_tcdrop_flap();
    if (part_explicit("tcdreal")) part_tcdrop_real();
    if (part_explicit("tcdpins")) part_tcdpins();
    if (part_on("falselow")) part_falselow_pins();
    if (part_on("row2")) part_row2_pin();
    if (part_on("g4ct")) part_g4ct_pins();
    if (part_on("tubefloor")) part_tubefloor_pins();
    if (part_explicit("frozentc")) { if (ftc_rows_on("faults")) part_frozentc_faults(); if (ftc_rows_on("stick")) part_frozentc_stick(); if (ftc_rows_on("healthy")) part_frozentc_healthy(); if (ftc_rows_on("half")) part_frozentc_half(); }
    printf("\n## g12study: CT shadow detector, false fires over every firing of this run (%ld firings, %ld zone-seconds of usable on-time)\n\n| N (usable on-seconds) |", s_ct12_runs, s_ct12_usable_s);
    for (int v = 0; v < G12_NVAR; v++) printf(" %.0f |", (double)k_g12_win[v]);
    printf("\n|---|---|---|---|---|---|---|---|\n| false fires |");
    for (int v = 0; v < G12_NVAR; v++) printf(" %d |", s_ct12_false_tot[v]);
    printf("\n");
    if (part_on("faults") || part_on("all")) TEST_CHECK(s_ct12_false_tot[3] == 0 && s_ct12_false_tot[4] == 0, "g12study: the CT shadow detector (N = 20, 30) has no false fire in any firing of the study");
    if (getenv("KILN_TUBE_PART") && strstr(getenv("KILN_TUBE_PART"), "ownerfit")) part_ownerfit();
    {   /* the owner_real rehearsal and the estimate table run only when named or in "all" (the default host-test run would take about 2 min longer) */
        const char *pe = getenv("KILN_TUBE_PART");
        if (pe && *pe && (strstr(pe, "ownerreal") || !strcmp(pe, "all"))) part_ownerreal(); /* not in the default host-tier run (about 2 min): KILN_TUBE_PART=ownerreal or all */
        if (pe && *pe && (strstr(pe, "stockest") || !strcmp(pe, "all"))) part_stockest();
    }
    if (getenv("KILN_TUBE_PART") && strstr(getenv("KILN_TUBE_PART"), "rehearse")) part_rehearse();
    if (getenv("KILN_TUBE_PART") && strstr(getenv("KILN_TUBE_PART"), "wtop")) part_wtop();
    if (part_explicit("rxcmp")) part_rxcmp(); /* docs/sim/REALEXEC_HARNESS.md: only when named */
    else if (!getenv("KILN_WT7") && part_on("wtpins")) wt_default_pins();
    if (!getenv("KILN_WT7") && part_on("atswrev")) atswrev_default_pins();
    if (!getenv("KILN_WT7") && part_on("atswrev")) atswing_default_pins();
    if (!getenv("KILN_WT7") && part_on("atswrev")) rldead_default_pins();
    if (getenv("KILN_TUBE_PART") && strstr(getenv("KILN_TUBE_PART"), "atswmat")) atswmat_part();
    printf("\ndone (%d harness checks, %d failed)\n", g_test_count, g_test_failures);
    return g_test_failures == 0 ? 0 : 1;
}
