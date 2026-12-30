// sim_cooldown_g4 -- CL-03 / "coolend" phase 1: MEASUREMENT ONLY (no gate; exit 0 unless a harness invariant breaks).
// How guard 4 ("heat off but temperature is not falling") behaves at the tail of a programmed cool-down on real plant
// presets, with the REAL thermal_guard_tick, and how fast a welded relay injected in that tail is caught by guard 3 (no CT),
// guard 3 with a current sensor, and guard 4 alone.
//
// Plant: sim_kiln presets (small / medium / large size points and the owner 23x29 in kiln with tubed thermocouples), steady at
// 900 C, then the heat is cut and the shared setpoint falls 300 C/h to the target (the kiln cools more slowly than that, so
// every zone is above band with the heat off for the whole tail: the exact shape guard 4 judges). The zones sit well above
// the guard-1/2 windows' interest (duty 0). Guards run per zone at 10 s ticks, ambient 20 and 35 C.
//   Env: KILN_CD_PART = cool | weld | all (unset = nothing runs); KILN_CD_TAU_MODEL = 1: feed the guard a model tau measured from the plant
//   (natural_cool_rate from the true local cooling), 0 (default) = no model (the 43200 s constant).
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "sim_plant.h"
#include "sim_kiln_presets.h"
#include "../drivers/control/thermal_guard.h"

#define DT 10.0f
#define G4_TAIL_RISE_C_DISPLAY 1.0f /* informational: thermal_guard.c G4_TAIL_RISE_C */
#define MAXZ 3
#define BAND 25.0f
static float s_start_c = 900.0f;
#define START_C s_start_c
#define COOL_C_PER_H 300.0f
#define RING 61 /* 600 s of 10 s samples + 1 */

typedef enum { M_FULL_NOCT = 0, M_FULL_CT = 1, M_G4_ONLY = 2, M_N } mode_t_;

typedef struct {
    const char *name;
    bool owner;
    sim_kiln_cfg_t cfg;
} kiln_t;

static float s_noise_c = 0.0f;  /* KILN_CD_NOISE: reading noise (the plant's deterministic peak-to-peak noise), C */
static float s_inj_c = -1.0f;   /* KILN_CD_INJ_C: inject the weld when zone 0 first reads at or below this (default target + 40) */
static bool build_inner(const char *name, float amb, kiln_t *k);
static bool build(const char *name, float amb, kiln_t *k)
{
    bool ok = build_inner(name, amb, k);
    if (ok) k->cfg.sensor_noise_c = s_noise_c;
    return ok;
}
static bool build_inner(const char *name, float amb, kiln_t *k)
{
    memset(k, 0, sizeof(*k));
    k->name = name;
    if (strcmp(name, "size_12h_3z") == 0) { /* 2x slower than size_6h_3z */
        sim_kiln_size_params_t sp;
        sim_kiln_size_params_default(&sp);
        sp.size = 4.0f;
        if (!sim_kiln_preset_sized(&sp, &k->cfg)) return false;
        for (int i = 0; i < k->cfg.zone_count; i++) k->cfg.zone[i].plant.ambient_c = amb;
        return true;
    }
    if (strcmp(name, "owner_23x29") == 0 || strncmp(name, "owner_real", 10) == 0) {
        sim_kiln_owner_params_t p;
        sim_kiln_owner_params_default(&p);
        p.ambient_c = amb;
        if (strncmp(name, "owner_real", 10) == 0) {
            /* scaled to the owner's real kiln (read 2026-12-20): the stock preset heats about 1.5-3x too fast (real: 6-7 C/min at full power cold, 1.6-1.8 C/min at duty 0.14-0.32;
             * first responses Top 137 s, Mid 141 s, Bot 227 s). Heat capacity x2 (same power, same loss: heating rate / 2, the cooling time constant x2 as well, the
             * conservative side for guard 4) and a weaker bottom tip weight for the slower bottom tube. KILN_CD_BOT_BIAS / KILN_CD_CAP_MULT override. */
            p.c_tot_j_per_c *= getenv("KILN_CD_CAP_MULT") ? (float)atof(getenv("KILN_CD_CAP_MULT")) : 2.0f;
            p.bias[0] = getenv("KILN_CD_BOT_BIAS") ? (float)atof(getenv("KILN_CD_BOT_BIAS")) : 0.03f;
        }
        p.tc = SIM_OWNER_TC_TUBE;
        if (strncmp(name, "owner_real_l", 12) == 0) { /* tube scaled so the cold tube lag (wall + wire stage time constants at 20 C) is the named number of seconds */
            const float want = (float)atof(name + 12);
            const float od0 = p.tube.tube_od_mm > 0.0f ? p.tube.tube_od_mm : 13.0f, wd0 = p.tube.tube_wire_d_mm > 0.0f ? p.tube.tube_wire_d_mm : 3.26f;
            float lo = 0.2f, hi = 6.0f;
            for (int it = 0; it < 40; it++) {
                const float f = 0.5f * (lo + hi);
                sim_plant_cfg_t q;
                memset(&q, 0, sizeof(q));
                sim_tube_defaults(&q);
                q.tube_od_mm = od0 * f, q.tube_wire_d_mm = wd0 * f;
                const float lag = sim_tube_tau_wall_s(&q, 20.0f) + sim_tube_tau_wire_s(&q, 20.0f);
                if (lag < want) lo = f; else hi = f;
            }
            const float f = 0.5f * (lo + hi);
            sim_tube_defaults(&p.tube);
            p.tube.tube_od_mm = od0 * f, p.tube.tube_wire_d_mm = wd0 * f;
        }
        k->owner = true;
        return sim_kiln_preset_owner(&p, &k->cfg);
    }
    if (!sim_kiln_preset_by_name(name, &k->cfg)) return false;
    for (int i = 0; i < k->cfg.zone_count; i++) k->cfg.zone[i].plant.ambient_c = amb;
    return true;
}

/* put the plant on its steady state at a uniform duty whose middle-zone reading is START_C */
static bool steady_at_start(kiln_t *k, sim_kiln_state_t *st)
{
    float lo = 0.0f, hi = 1.0f;
    for (int it = 0; it < 30; it++) {
        float mid = 0.5f * (lo + hi), d[MAXZ] = {mid, mid, mid};
        sim_kiln_reset(st, &k->cfg);
        if (!sim_kiln_set_steady(st, &k->cfg, d)) return false;
        float r = sim_kiln_reading_c(st, &k->cfg, k->cfg.zone_count > 1 ? 1 : 0);
        if (r < START_C) lo = mid; else hi = mid;
    }
    float d[MAXZ] = {hi, hi, hi};
    sim_kiln_reset(st, &k->cfg);
    return sim_kiln_set_steady(st, &k->cfg, d);
}

typedef struct {
    bool tripped;      /* before the weld (or whole run when no weld) */
    double t_s;        /* since the cool began (cool case) or since the weld (weld case) */
    float temp_c;      /* reading at the trip */
    int reason;
    char detail[96];
    float nat_per600; /* measured natural fall over the 600 s before the trip, C */
    float need;
    unsigned exempt_windows;
    bool in_band;      /* no trip: time all zones entered the band */
    double t_band_s;
    double t_inj_s;    /* weld injection time since cool start */
    float inj_c;       /* reading when injected */
    float min_fall_above_band; /* smallest 600 s fall seen while above band with heat off */
    float min_fall_at_c;
    bool exempt_seen;
} res_t;

static void init_guard(thermal_guard_state_t *s, thermal_guard_cfg_t *cfg, mode_t_ m, float sp, float t, int zi)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->max_temp_c = 1300.0f;
    cfg->min_temp_c = -20.0f;
    cfg->sanity_rate_c_per_min = 0.5f;
    if (m == M_G4_ONLY) cfg->runaway_margin_c = 1e9f, cfg->runaway_rate_c_per_min = 1e9f; /* guard 3 inert: guard 4 alone */
    thermal_guard_reset(s);
    thermal_guard_input_t in;
    memset(&in, 0, sizeof(in));
    in.sensor_ok = true, in.dt_s = DT, in.measurement_c = t, in.setpoint_c = sp, in.commanded_duty = 0.5f; /* settled at setpoint */
    (void)thermal_guard_tick(s, cfg, &in);
    (void)zi;
}

/* PI controller (P band 20 C, integral time 1800 s, anti-windup): holds the setpoint while the kiln cools faster than the programmed ramp;
 * duty 0 while the kiln is above the setpoint (cooling slower than programmed), the case guard 4 judges */
static void pi_duty(const sim_kiln_state_t *st, const sim_kiln_cfg_t *cfg, int nz, float sp, float *integ, float *duty)
{
    for (int z = 0; z < nz; z++) {
        float e = sp - sim_kiln_reading_c(st, cfg, z);
        float u = e / 20.0f + integ[z];
        if (u < 0.0f) u = 0.0f;
        if (u > 1.0f) u = 1.0f;
        if (!(u >= 1.0f && e > 0.0f) && !(u <= 0.0f && e < 0.0f)) integ[z] += e / 20.0f * DT / 1800.0f;
        if (integ[z] < 0.0f) integ[z] = 0.0f;
        if (integ[z] > 1.0f) integ[z] = 1.0f;
        duty[z] = u;
    }
}

/* one scenario. weld < 0: none. Returns results per mode (tripped/time/temp). */
static double s_db_delay_s = -1.0; /* design B emulation: first 600 s window after the weld whose reading ROSE by >= 0.5 C */
static void run_case(kiln_t *k, float amb, float target, bool weld, bool tau_model, float wfrac, res_t out[M_N])
{
    sim_kiln_state_t st;
    memset(out, 0, sizeof(res_t) * M_N);
    if (!steady_at_start(k, &st)) { printf("steady failed %s\n", k->name); exit(2); }
    const int nz = k->cfg.zone_count;
    float integ[MAXZ] = {0, 0, 0};
    {   /* pre-roll: 4 h held at the start setpoint under the same controller (integrator settles) */
        float d[MAXZ];
        {   float d0[MAXZ] = {0, 0, 0};
            for (int z = 0; z < nz; z++) d0[z] = 0.0f;
            (void)d0; }
        for (int z = 0; z < nz; z++) integ[z] = 0.5f;
        for (int i = 0; i < 4 * 360; i++) { pi_duty(&st, &k->cfg, nz, START_C, integ, d); sim_kiln_step(&st, &k->cfg, d, DT); }
    }
    thermal_guard_state_t gs[M_N][MAXZ];
    thermal_guard_cfg_t gc[M_N][MAXZ];
    float sp = START_C;
    float ring[MAXZ][RING];
    int rp = 0, rn = 0;
    bool injected = false, armed = false, done[M_N] = {false};
    double t_arm = 0.0, db_next_s = 0.0;
    float db_ref_c = 0.0f;
    s_db_delay_s = -1.0;
    double t = 0.0, t_inj = 0.0;
    float inj_c = 0.0f;
    bool in_band_all = false;
    res_t *r = out;
    for (int m = 0; m < M_N; m++) out[m].min_fall_above_band = 1e9f;
    const double limit_s = 400.0 * 3600.0;
    int ndone_goal = weld ? M_N : 1;
    while (t < limit_s) {
        sp = fmaxf(target, START_C - COOL_C_PER_H / 3600.0f * (float)t);
        float duty[MAXZ];
        pi_duty(&st, &k->cfg, nz, sp, integ, duty);
        sim_kiln_step(&st, &k->cfg, duty, DT);
        t += DT;
        float rd[MAXZ];
        for (int z = 0; z < nz; z++) rd[z] = sim_kiln_reading_c(&st, &k->cfg, z), ring[z][rp] = rd[z];
        rp = (rp + 1) % RING;
        if (rn < RING) rn++;
        if (weld && armed && !injected && rd[0] <= (s_inj_c > 0.0f ? s_inj_c : target + 40.0f)) {
            sim_kiln_inject_fault(&st, &k->cfg, 0, SIM_ZONE_FAULT_RELAY_WELDED);
            injected = true;
            if (wfrac < 1.0f) sim_kiln_inject_element_weak(&st, &k->cfg, 0, wfrac);
            db_ref_c = rd[0];
            db_next_s = t + 600.0;
            t_inj = t;
            inj_c = rd[0];
            for (int m = 0; m < M_N; m++) {
                for (int z = 0; z < nz; z++) {
                    /* a fresh heat-off window from the injection (the cool tail is already heat-off): guard 3 baselines on its own */
                }
                out[m].t_inj_s = t, out[m].inj_c = inj_c;
            }
        }
        if (injected && s_db_delay_s < 0.0 && t >= db_next_s) { /* non-overlapping 600 s windows from the weld */
            if (rd[0] - db_ref_c >= 0.5f) s_db_delay_s = t - t_inj;
            db_ref_c = rd[0], db_next_s = t + 600.0;
        }
        int ndone = 0;
        in_band_all = true;
        if (!armed) { /* guards are watched once the cool is established (all readings 30 C under the start): the first minutes after the cut are the heat-off settle guard 3 handles with its model, not this study's subject */
            bool all_below = true;
            for (int z = 0; z < nz; z++) if (rd[z] > START_C - 30.0f) all_below = false;
            if (!all_below) continue;
            armed = true;
            for (int m = 0; m < M_N; m++) for (int z = 0; z < nz; z++) init_guard(&gs[m][z], &gc[m][z], (mode_t_)m, sp, rd[z], z);
            t_arm = t;
        }
        for (int m = 0; m < M_N; m++) {
            if (done[m]) { ndone++; continue; }
            if (!weld && m != 0) { done[m] = true; ndone++; continue; }
            for (int z = 0; z < nz; z++) {
                thermal_guard_input_t in;
                memset(&in, 0, sizeof(in));
                in.sensor_ok = true, in.dt_s = DT, in.measurement_c = rd[z], in.setpoint_c = sp, in.commanded_duty = duty[z];
                float fall = 0.0f;
                if (rn >= RING) fall = ring[z][rp] - rd[z]; /* oldest sample (600 s ago) minus now */
                if (tau_model && rn >= RING && fall > 0.01f && rd[z] > amb + 1.0f) {
                    float rate_c_per_s = fall / 600.0f; /* the plant's own local cooling = what a perfect model reports */
                    float tau = (rd[z] - amb) / rate_c_per_s;
                    in.natural_cool_rate_c_per_min = thermal_guard_natural_cool_rate(rd[z], amb, tau);
                    in.natural_cool_rate_tail_c_per_min = thermal_guard_natural_cool_rate_tail(rd[z], amb, tau);
                } else {
                    in.natural_cool_rate_c_per_min = thermal_guard_natural_cool_rate(rd[z], amb, 0.0f);
                    in.natural_cool_rate_tail_c_per_min = thermal_guard_natural_cool_rate_tail(rd[z], amb, 0.0f);
                }
                if (m == M_FULL_CT) {
                    in.ct_evidence = true, in.ct_veto = true, in.ct_live_run = true, in.ct_live_stretch = true, in.ct_weld_threshold_a = 3.0f;
                    in.ct_current_a = (injected && z == 0) ? 14.0f : 0.0f;
                }
                if (rd[z] > sp + BAND) {
                    if (rn >= RING && fall < out[m].min_fall_above_band) out[m].min_fall_above_band = fall, out[m].min_fall_at_c = rd[z];
                }
                if (rd[z] > target + BAND) in_band_all = false;
                if (thermal_guard_tick(&gs[m][z], &gc[m][z], &in)) {
                    res_t *o = &out[m];
                    o->tripped = true;
                    o->t_s = weld ? (injected ? t - t_inj : -1.0) : t - t_arm;
                    o->temp_c = rd[z];
                    o->reason = (int)gs[m][z].reason;
                    snprintf(o->detail, sizeof(o->detail), "z%d %s", z, gs[m][z].detail);
                    o->nat_per600 = fall;
                    o->need = gs[m][z].cool_need_c;
                    o->exempt_windows = gs[m][z].cool_exempt_windows;
                    done[m] = true;
                    break;
                }
                out[m].exempt_windows = gs[m][z].cool_exempt_windows > out[m].exempt_windows ? gs[m][z].cool_exempt_windows : out[m].exempt_windows;
            }
            if (done[m]) ndone++;
        }
        if (!weld && in_band_all && !done[0]) {
            r->in_band = true, r->t_band_s = t;
            return;
        }
        if (weld && injected && ndone >= ndone_goal && (s_db_delay_s >= 0.0 || t - t_inj > 4.0 * 3600.0)) return;
        if (weld && injected && t - t_inj > 12.0 * 3600.0) return;
        if (!weld && done[0]) return;
        (void)amb;
    }
}

static void part_cool(void)
{
    static const char *kilns[] = {"size_45min_2z", "size_3h_3z", "size_6h_3z", "size_12h_3z", "owner_23x29", "owner_real"};
    static const float ambs[] = {13.0f, 20.0f, 35.0f};
    const bool tm = getenv("KILN_CD_TAU_MODEL") && atoi(getenv("KILN_CD_TAU_MODEL"));
    printf("\n## Cool-down tail, heat off, setpoint falls %.0f C/h from %.0f C; guard-4 band %.0f C; tau model fed to guard: %s\n", (double)COOL_C_PER_H, (double)START_C, (double)BAND, tm ? "measured (perfect)" : "none (43200 s)");
    printf("\n| kiln | amb | target | guard 4 trips | at t (h) | reading (C) | nat. fall /600 s there (C) vs 0.5 | smallest 600 s fall seen above band (C @ C) | exempt windows (g4cool) | in band at (h) |\n|---|---|---|---|---|---|---|---|---|---|\n");
    for (int ki = 0; ki < 6; ki++)
        for (int ai = 0; ai < 3; ai++) {
            const float amb = ambs[ai];
            const float targets[5] = {150, 100, 60, 40, amb + 5};
            for (int ti = 0; ti < 5; ti++) {
                if (ti == 3 && amb + 5.0f == 40.0f) continue;
                if (targets[ti] < amb + 5.0f - 0.1f) continue; /* duplicate row */
                kiln_t k;
                if (!build(kilns[ki], amb, &k)) { printf("no preset %s\n", kilns[ki]); exit(2); }
                res_t r[M_N];
                run_case(&k, amb, targets[ti], false, tm, 1.0f, r);
                printf("| %s | %.0f | %.0f | %s | %.1f | %.1f | %.2f | %.2f @ %.0f | %u | %.1f |\n", kilns[ki], (double)amb, (double)targets[ti],
                       r[0].tripped ? "YES" : "no", r[0].tripped ? r[0].t_s / 3600.0 : 0.0, (double)r[0].temp_c, (double)r[0].nat_per600,
                       (double)r[0].min_fall_above_band, (double)r[0].min_fall_at_c, r[0].exempt_windows, r[0].in_band ? r[0].t_band_s / 3600.0 : -1.0);
                if (r[0].tripped || r[0].in_band == false) { }
                if (r[0].tripped) printf("|  |  |  | detail: %s |||||||\n", r[0].detail);
            }
        }
}

static void part_weld(void)
{
    static const char *kilns[] = {"size_45min_2z", "size_3h_3z", "owner_23x29", "owner_real"};
    static const float ambs[] = {20.0f, 35.0f};
    printf("\n## Zone 0 welded on when its reading first falls within 40 C of the target (heat off in the tail); delay = seconds after the weld\n");
    printf("\n| kiln | amb | target | injected at (h) / C | g3 no CT: delay s / C at trip | g3 + CT: delay s / C | guard 4 alone: delay s / C (reason) |\n|---|---|---|---|---|---|---|\n");
    for (int ki = 0; ki < 4; ki++)
        for (int ai = 0; ai < 2; ai++) {
            const float amb = ambs[ai];
            const float targets[4] = {150, 100, 60, amb + 5};
            for (int ti = 0; ti < 4; ti++) {
                kiln_t k;
                if (!build(kilns[ki], amb, &k)) exit(2);
                res_t r[M_N];
                run_case(&k, amb, targets[ti], true, getenv("KILN_CD_TAU_MODEL") && atoi(getenv("KILN_CD_TAU_MODEL")), 1.0f, r);
                char c[M_N][80];
                for (int m = 0; m < M_N; m++) {
                    if (!r[m].tripped) snprintf(c[m], sizeof(c[m]), "none in 12 h");
                    else if (r[m].t_s < 0.0) snprintf(c[m], sizeof(c[m]), "PRE-EMPTED (false trip before weld) r%d", r[m].reason);
                    else snprintf(c[m], sizeof(c[m]), "%.0f / %.0f (r%d)", r[m].t_s, (double)r[m].temp_c, r[m].reason);
                }
                printf("| %s | %.0f | %.0f | %.2f / %.0f | %s | %s | %s |\n", kilns[ki], (double)amb, (double)targets[ti], r[0].t_inj_s / 3600.0, (double)r[0].inj_c, c[0], c[1], c[2]);
            }
        }
}

/* partial welds: the welded element delivers only the fraction w of its power (owner kiln). A partial weld near the cool's end only stalls or slows the fall;
 * g3 needs a rise, guard 4 (real code, g3 inert) needs the fall to miss 0.5 C per 600 s; design B emulated: a 600 s window that ROSE by 0.5 C or more. */
static void part_partial(void)
{
    printf("\n## Partial weld on zone 0 of the owner kiln (weld injected within 40 C of target), delay s / reading C at trip; 12 h limit\n");
    printf("\n| amb | target | weld fraction | g3 no CT | g3 + CT | guard 4 alone (real) | design B (rise >= 0.5 C in a 600 s window), emulated |\n|---|---|---|---|---|---|---|\n");
    static const float ws[] = {0.02f, 0.05f, 0.2f};
    for (int ai = 0; ai < 2; ai++)
        for (int ti = 0; ti < 2; ti++)
            for (int wi = 0; wi < 3; wi++) {
                const float amb = ai ? 35.0f : 20.0f, target = ti ? amb + 5.0f : 60.0f;
                kiln_t k;
                build(getenv("KILN_CD_PARTIAL_KILN") ? getenv("KILN_CD_PARTIAL_KILN") : "owner_23x29", amb, &k);
                res_t r[M_N];
                run_case(&k, amb, target, true, getenv("KILN_CD_TAU_MODEL") && atoi(getenv("KILN_CD_TAU_MODEL")), ws[wi], r);
                char c[M_N][48];
                for (int m = 0; m < M_N; m++) {
                    if (!r[m].tripped) snprintf(c[m], sizeof(c[m]), "none");
                    else snprintf(c[m], sizeof(c[m]), "%.0f / %.0f", r[m].t_s, (double)r[m].temp_c);
                }
                char db[32];
                if (s_db_delay_s < 0.0) snprintf(db, sizeof(db), "none"); else snprintf(db, sizeof(db), "%.0f", s_db_delay_s);
                printf("| %.0f | %.0f | %.2f | %s | %s | %s | %s |\n", (double)amb, (double)target, (double)ws[wi], c[0], c[1], c[2], db);
            }
}

/* flat / slowly cooling synthetic tails through the real guard: 200 h per noise level, zero trips expected. Uniform noise of +-n/2 (peak to peak n). */
static unsigned s_rng = 12345u;
static float urand(void) { s_rng = s_rng * 1664525u + 1013904223u; return ((s_rng >> 8) & 0xFFFF) / 65535.0f - 0.5f; }
static float grand(void) { float a = 0; for (int i = 0; i < 12; i++) a += urand() + 0.5f; return a - 6.0f; } /* ~N(0,1) */
static void part_flat(void)
{
    printf("\n## Flat / slowly cooling tails, real guard 4, heat off, 200 simulated hours per row (10 s ticks); trips counted (zero wanted)\n");
    printf("\n| tail | noise p-p (C) | model | rise window | hours | trips |\n|---|---|---|---|---|---|\n");
    static const float noise[] = {0.3f, 0.5f, 1.0f, -0.3f, -0.5f}; /* >0 uniform peak-to-peak, <0 gaussian sigma */
    static const float slope_c_per_h[] = {0.0f, -0.1f, -0.5f};
    for (int ni = 0; ni < 5; ni++)
        for (int si = 0; si < 3; si++)
            for (int mi = 0; mi < 2; mi++) {
                thermal_guard_cfg_t cfg = {.max_temp_c = 1400.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f}; /* guard 3 inert: its own rate path false-trips on white gaussian noise at 10 s ticks (outside this study) */
                thermal_guard_state_t s;
                thermal_guard_reset(&s);
                thermal_guard_input_t in;
                memset(&in, 0, sizeof(in));
                in.sensor_ok = true, in.dt_s = DT;
                float base = 60.0f;
                in.measurement_c = base, in.setpoint_c = base, in.commanded_duty = 0.5f;
                (void)thermal_guard_tick(&s, &cfg, &in);
                in.commanded_duty = 0.0f, in.setpoint_c = 15.0f;
                int trips = 0;
                const long n = 200L * 360L;
                double hrs = 0.0;
                for (long k = 0; k < n; k++) {
                    float true_c = base + slope_c_per_h[si] * (float)(k * DT / 3600.0);
                    if (true_c < 45.0f) true_c = 45.0f;
                    in.measurement_c = true_c + (noise[ni] > 0.0f ? noise[ni] * urand() : -noise[ni] * grand());
                    in.natural_cool_rate_c_per_min = thermal_guard_natural_cool_rate(in.measurement_c, 20.0f, mi ? 14600.0f : 0.0f);
                    in.natural_cool_rate_tail_c_per_min = thermal_guard_natural_cool_rate_tail(in.measurement_c, 20.0f, mi ? 14600.0f : 0.0f);
                    if (thermal_guard_tick(&s, &cfg, &in)) { trips++; hrs = k * DT / 3600.0; printf("  (trip: %s)\n", s.detail); break; }
                }
                printf("| %s | %s%.1f | %s | %.1f C | %.0f | %d |\n", si == 0 ? "flat 60 C" : (si == 1 ? "-0.1 C/h" : "-0.5 C/h"), noise[ni] < 0 ? "gauss sigma " : "p-p ", (double)fabsf(noise[ni]), mi ? "tau 14600" : "none", (double)G4_TAIL_RISE_C_DISPLAY, trips ? hrs : 200.0, trips);
            }
}

/* First response and heating rates from ambient 19 C, all zones full duty (calibration of owner_real against the real kiln). */
static void part_firstresp(void)
{
    printf("\n## First response (heat on to +1 C of the reading), full power from 19 C\n\n| kiln | zone | first response (s) | rate 30-100 C (C/min) |\n|---|---|---|---|\n");
    static const char *kilns[] = {"owner_23x29", "owner_real"};
    for (int ki = 0; ki < 2; ki++) {
        kiln_t k;
        build(kilns[ki], 19.0f, &k);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &k.cfg);
        double t1[MAXZ] = {-1, -1, -1}, ta[MAXZ] = {-1, -1, -1}, tb[MAXZ] = {-1, -1, -1};
        float d[MAXZ] = {1, 1, 1};
        const int nz = k.cfg.zone_count;
        for (long i = 1; i < 20000; i++) {
            sim_kiln_step(&st, &k.cfg, d, 1.0f);
            for (int z = 0; z < nz; z++) {
                float r = sim_kiln_reading_c(&st, &k.cfg, z);
                if (t1[z] < 0 && r >= 20.0f) t1[z] = (double)i;
                if (ta[z] < 0 && r >= 30.0f) ta[z] = (double)i;
                if (tb[z] < 0 && r >= 100.0f) tb[z] = (double)i;
            }
        }
        for (int z = 0; z < nz; z++) printf("| %s | %d | %.0f | %.2f |\n", kilns[ki], z, t1[z], 70.0 / ((tb[z] - ta[z]) / 60.0));
    }
}

/* Tube catch-up: heat cut at full power during a climb the moment the reading reaches `held`; the tubed reading keeps rising for minutes. The setpoint is 60 C; the zone
 * leaves guard 4's band `late_s` seconds after the cut (setpoint equal to the held reading until then): 0 = early (the windows start at the cut), later values shift
 * the 600 s windows into the catch-up. tau_model > 0 feeds that stored model tau to the guard. Full guards and guard 4 alone, 4 h after the cut. */
typedef struct { float max_rise_c; double at_s; char res[2][160]; } cu_res_t;
static void catchup_case(const char *kiln, float held, float late_s, float tau_model, cu_res_t *o)
{
    kiln_t k;
    build(kiln, 20.0f, &k);
    s_start_c = held - 60.0f;
    sim_kiln_state_t st;
    if (!steady_at_start(&k, &st)) exit(2);
    const int nz = k.cfg.zone_count;
    float d[MAXZ];
    for (int i = 0; i < 20 * 360; i++) {
        bool all = true;
        for (int z = 0; z < nz; z++) { bool below = sim_kiln_reading_c(&st, &k.cfg, z) < held; d[z] = below ? 1.0f : 0.0f; all = all && !below; }
        if (all) break;
        sim_kiln_step(&st, &k.cfg, d, DT);
    }
    thermal_guard_state_t gs[2][MAXZ];
    thermal_guard_cfg_t gc[2][MAXZ];
    for (int m = 0; m < 2; m++)
        for (int z = 0; z < nz; z++) init_guard(&gs[m][z], &gc[m][z], m ? M_G4_ONLY : M_FULL_NOCT, held, sim_kiln_reading_c(&st, &k.cfg, z), z);
    float r0z[MAXZ], rmax = 0.0f;
    for (int z = 0; z < nz; z++) r0z[z] = sim_kiln_reading_c(&st, &k.cfg, z);
    double tmax = 0.0;
    snprintf(o->res[0], sizeof(o->res[0]), "none");
    snprintf(o->res[1], sizeof(o->res[1]), "none");
    for (long i = 1; i <= 4 * 360; i++) {
        float zero[MAXZ] = {0, 0, 0};
        sim_kiln_step(&st, &k.cfg, zero, DT);
        for (int z = 0; z < nz; z++) {
            float r = sim_kiln_reading_c(&st, &k.cfg, z);
            if (r - r0z[z] > rmax) rmax = r - r0z[z], tmax = i * DT;
            for (int m = 0; m < 2; m++) {
                if (gs[m][z].is_tripped) continue;
                thermal_guard_input_t in;
                memset(&in, 0, sizeof(in));
                in.sensor_ok = true, in.dt_s = DT, in.measurement_c = r, in.setpoint_c = (i * DT < late_s) ? held : 60.0f, in.commanded_duty = 0.0f;
                in.natural_cool_rate_c_per_min = thermal_guard_natural_cool_rate(r, 20.0f, tau_model);
                in.natural_cool_rate_tail_c_per_min = thermal_guard_natural_cool_rate_tail(r, 20.0f, tau_model);
                if (thermal_guard_tick(&gs[m][z], &gc[m][z], &in)) snprintf(o->res[m], sizeof(o->res[m]), "z%d TRIP %.0f s at %.1f C (cut %.1f): %.50s", z, i * DT, (double)r, (double)r0z[z], gs[m][z].detail);
            }
        }
    }
    o->max_rise_c = rmax, o->at_s = tmax;
    s_start_c = 900.0f;
}

static void part_catchup(void)
{
    printf("\n## Heat cut during a full-power climb at the listed reading (tube catch-up), setpoint 60 C; largest rise of any zone after the cut and any trip in 4 h\n\n");
    printf("| kiln | stored tau (s) | cut at (C) | band entry after cut (s) | max rise (C) | at (s) | full guards | guard 4 alone |\n|---|---|---|---|---|---|---|---|\n");
    static const char *kilns[] = {"owner_23x29", "owner_real", "owner_real_l437", "owner_real_l300"};
    static const float held_nm[] = {220.0f, 170.0f, 140.0f, 110.0f};
    static const float held_m[] = {60.0f, 45.0f};
    static const float late[] = {0.0f, 200.0f, 400.0f};
    for (int ki = 0; ki < 4; ki++)
        for (int mi = 0; mi < 2; mi++) {
            const int nh = mi ? 2 : 4;
            for (int hi = 0; hi < nh; hi++)
                for (int li = 0; li < 3; li++) {
                    cu_res_t o;
                    const float held = mi ? held_m[hi] : held_nm[hi];
                    catchup_case(kilns[ki], held, late[li], mi ? 14600.0f : 0.0f, &o);
                    printf("| %s | %s | %.0f | %.0f | %.1f | %.0f | %s | %s |\n", kilns[ki], mi ? "14600" : "none", (double)held, (double)late[li], (double)o.max_rise_c, o.at_s, o.res[0], o.res[1]);
                }
        }
}

/* Default run (no KILN_CD_PART): the headline numbers the SAFETY_CASE quotes, gated. Every row is a real thermal_guard_tick on the sim kiln; a drift of the guard or the plant
 * moves a number and fails here instead of silently changing the doc. Times are seconds after the weld. */
int g_test_failures = 0;
int g_test_count = 0;
static void gate_weld(const char *kiln, float amb, float target, float wfrac, double g3_lo, double g3_hi, double g4_lo, double g4_hi, const char *what)
{
    kiln_t k;
    build(kiln, amb, &k);
    res_t r[M_N];
    run_case(&k, amb, target, true, false, wfrac, r);
    char msg[200];
    snprintf(msg, sizeof(msg), "%s: guard 3 without CT %.0f..%.0f s after the weld (got %s %.0f)", what, g3_lo, g3_hi, r[0].tripped ? "trip" : "none", r[0].t_s);
    TEST_CHECK(g3_hi < 0 ? !r[0].tripped : (r[0].tripped && r[0].t_s >= g3_lo && r[0].t_s <= g3_hi), msg);
    snprintf(msg, sizeof(msg), "%s: guard 4 alone %.0f..%.0f s after the weld (got %s %.0f)", what, g4_lo, g4_hi, r[2].tripped ? "trip" : "none", r[2].t_s);
    TEST_CHECK(g4_hi < 0 ? !r[2].tripped : (r[2].tripped && r[2].t_s >= g4_lo && r[2].t_s <= g4_hi), msg);
}

static unsigned s_rng_gate = 0;
/* 200 simulated hours of a flat 60 C tail with white reading noise, heat off, real guard 4 (guard 3 inert): trips counted */
static int gate_flat_trips(float noise_pp, float sigma, bool model)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1400.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f};
    thermal_guard_state_t s;
    thermal_guard_reset(&s);
    thermal_guard_input_t in;
    memset(&in, 0, sizeof(in));
    in.sensor_ok = true, in.dt_s = DT, in.measurement_c = 60.0f, in.setpoint_c = 60.0f, in.commanded_duty = 0.5f;
    (void)thermal_guard_tick(&s, &cfg, &in);
    in.commanded_duty = 0.0f, in.setpoint_c = 15.0f;
    s_rng = 12345u + s_rng_gate++;
    for (long k = 0; k < 200L * 360L; k++) {
        in.measurement_c = 60.0f + (sigma > 0.0f ? sigma * grand() : noise_pp * urand());
        in.natural_cool_rate_c_per_min = thermal_guard_natural_cool_rate(in.measurement_c, 20.0f, model ? 14600.0f : 0.0f);
        in.natural_cool_rate_tail_c_per_min = thermal_guard_natural_cool_rate_tail(in.measurement_c, 20.0f, model ? 14600.0f : 0.0f);
        if (thermal_guard_tick(&s, &cfg, &in)) return 1;
    }
    return 0;
}

static void gate_cool(const char *kiln, float amb, float target, float noise, bool model, const char *what)
{
    const float save = s_noise_c;
    s_noise_c = noise;
    kiln_t k;
    build(kiln, amb, &k);
    res_t r[M_N];
    run_case(&k, amb, target, false, model, 1.0f, r);
    s_noise_c = save;
    char msg[200];
    snprintf(msg, sizeof(msg), "cool-down tail %s: no guard 4 trip (got %s at %.1f h, %.1f C)", what, r[0].tripped ? "TRIP" : "none", r[0].t_s / 3600.0, (double)r[0].temp_c);
    TEST_CHECK(!r[0].tripped, msg);
}

static void part_gate(void)
{
    /* M1: the model-fed cool-down tail (size_12h_3z: stored tau about 96000 s) must not trip at 0.5 C p-p noise; the original size_6h_3z false trip stays gone */
    gate_cool("size_12h_3z", 13.0f, 100.0f, 0.5f, true, "size_12h_3z, model, noise 0.5, ambient 13, target 100");
    gate_cool("size_12h_3z", 20.0f, 60.0f, 0.5f, true, "size_12h_3z, model, noise 0.5, ambient 20, target 60");
    gate_cool("size_12h_3z", 35.0f, 150.0f, 0.5f, true, "size_12h_3z, model, noise 0.5, ambient 35, target 150");
    gate_cool("size_6h_3z", 20.0f, 25.0f, 0.0f, false, "size_6h_3z, no model, ambient 20, target 25");
    TEST_CHECK(gate_flat_trips(0.0f, 0.5f, false) == 0 && gate_flat_trips(0.0f, 0.5f, true) == 0, "200 h flat tail, gaussian sigma 0.5 C white reading noise, with and without a model: zero trips (60 s means)");
    TEST_CHECK(gate_flat_trips(1.0f, 0.0f, false) == 0, "200 h flat tail, 1.0 C p-p uniform noise, no model: zero trips");
    /* full welds, owner kiln, no stored model: above the switch point (150 C target, weld at 190 C) guard 4 alone is exactly dev's 310 s; below it (60 C target) two rising windows */
    /* g4ct (owner decision 2026-12-21): no current sensor in this harness, so guard 4 alone gets the 10 minute grace: dev 300..320 s plus 600 s. */
    gate_weld("owner_23x29", 20.0f, 150.0f, 1.0f, 130, 150, 890, 930, "full weld, target 150"); /* G3NOISE: the rate verdict needs three windows (+60 s); before 70..90 */
    gate_weld("owner_23x29", 20.0f, 60.0f, 1.0f, 120, 140, 950, 970, "full weld, target 60");
    /* partial welds below the switch point (target 25 C): still caught */
    gate_weld("owner_23x29", 20.0f, 25.0f, 0.05f, 1360, 1380, 1360, 1380, "5 percent weld, target 25");
    gate_weld("owner_23x29", 20.0f, 25.0f, 0.20f, 290, 310, 1360, 1380, "20 percent weld, target 25"); /* G3NOISE +60 s; before 230..250 */
    gate_weld("owner_real_l437", 20.0f, 25.0f, 0.05f, 1810, 1830, 1810, 1830, "5 percent weld, tube lag 437 s, target 25");
    gate_weld("owner_real_l437", 20.0f, 25.0f, 0.20f, 1210, 1230, 1210, 1230, "20 percent weld, tube lag 437 s, target 25");
    gate_weld("owner_23x29", 20.0f, 25.0f, 0.02f, -1, -1, -1, -1, "2 percent weld, target 25 (not caught by the thermal guards: harmless equilibrium)");
    cu_res_t o;
    catchup_case("owner_real_l437", 140.0f, 0.0f, 0.0f, &o);
    TEST_CHECK(o.max_rise_c > 3.0f && strcmp(o.res[1], "none") == 0, "tube catch-up: 437 s cold tube lag, cut at 140 C (below the switch point): the zone rises, guard 4 alone does not trip (guard 3 may, it sees a 20 C rise with heat off)");
    catchup_case("owner_real_l437", 110.0f, 200.0f, 0.0f, &o);
    TEST_CHECK(o.max_rise_c > 3.0f && strcmp(o.res[1], "none") == 0, "tube catch-up: 437 s tube lag, cut at 110 C, band entry 200 s after the cut: no trip");
}

int main(void)
{
    const char *p = getenv("KILN_CD_PART");
    if (getenv("KILN_CD_NOISE")) s_noise_c = (float)atof(getenv("KILN_CD_NOISE"));
    if (getenv("KILN_CD_INJ_C")) s_inj_c = (float)atof(getenv("KILN_CD_INJ_C"));
    if (p && (strcmp(p, "all") == 0 || strstr(p, "flat"))) part_flat();
    if (p && strstr(p, "firstresp")) part_firstresp();
    if (p && strstr(p, "catchup")) part_catchup();
    if (!p) { part_gate(); printf("sim_cooldown_g4: gate %d checks, %d failed (measurement parts: KILN_CD_PART=cool|weld|partial|flat|firstresp|catchup|all)\n", g_test_count, g_test_failures); return g_test_failures ? 1 : 0; }
    if (strcmp(p, "all") == 0 || strstr(p, "cool")) part_cool();
    if (strcmp(p, "all") == 0 || strstr(p, "weld")) part_weld();
    if (strcmp(p, "all") == 0 || strstr(p, "partial")) part_partial();
    return 0;
}
