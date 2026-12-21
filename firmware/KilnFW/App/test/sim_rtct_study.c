// sim_rtct_study -- MEASURE-ONLY study (package rtct, phase 1): a ride-through zone (dead TC, copies a neighbour's duty) at high duty never
// gives guard 3's CT path a clean off-stretch. Not in the check suite; standalone exe (see build_sim_rtct_study.ps1).
// Plant: size_3h_3z (medium) and size_6h_3z (large) presets. The middle zone is the ride-through zone; the two outer zones run open loop at
// the same duty d. The plant starts on its steady state at the uniform hold duty for temperature T, then every zone is commanded duty d
// (a ramp or hold segment at that duty). The ride-through zone's relay is rendered by the real heater_output_duty() (60 s window, 10 s
// min-on floor, 2 s min-off). A weld = SIM_ZONE_FAULT_RELAY_WELDED on the middle zone at t=0.
// Detectors run side by side in the same pass (a weld ignores the command, so the plant does not depend on them):
//   TODAY  real thermal_guard_ct_tick() (relay_held_off as the executor sets it: duty > 0 and duty*60 s < 10 s)
//   ACC    design (a): accumulate current-while-commanded-off across off-stretches, skip the first S s of each, trip on T_ACC s within 5 min
//   FORCED design (b): every N min hold the zone off W s, sample the CT after the settle, trip after two consecutive flagged windows
// CT: first-order lag with time constant tau_ct on the 14 A element current (10 s = the owner's CT: below 3 A after 15 s).
// Env: KILN_RTCT_HORIZON_S (default 14400).
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim_plant.h"
#include "sim_kiln_presets.h"
#include "../drivers/control/thermal_guard.h"
#include "../drivers/control/heater_output.h"
#include "../drivers/control/ridethru_window.h"

#define NZ 3
#define RT 1
#define CT_ON_A 14.0f
#define CT_THR_A 1.5f /* the production weld threshold floor: max(committed present current, 1.5 A) */
#define ACC_SKIP_S 15
#define ACC_NEED_S 60
#define ACC_WIN_S 300

static const float kT[3] = {600.0f, 1000.0f, 1250.0f};
static const float kD[7] = {0.3f, 0.5f, 0.7f, 0.8f, 0.9f, 0.95f, 1.0f};

static bool make(const char *name, sim_kiln_cfg_t *c)
{
    if (!strcmp(name, "owner_real")) { /* the owner kiln scaled to the real one: about 6 to 7 C/min at full power from cold (stock owner preset is about 3x faster): 3x capacity */
        sim_kiln_owner_params_t op;
        sim_kiln_owner_params_default(&op);
        op.c_tot_j_per_c *= 3.0f;
        return sim_kiln_preset_owner(&op, c);
    }
    return sim_kiln_preset_by_name(name, c);
}

/* uniform duty whose steady reading is t_c (bisection); <0 if unreachable */
static float hold_duty(const sim_kiln_cfg_t *c, float t_c)
{
    float lo = 0.0f, hi = 1.0f;
    for (int it = 0; it < 40; it++) {
        float m = 0.5f * (lo + hi), du[NZ] = {m, m, m}, r = 0.0f;
        sim_kiln_state_t s;
        sim_kiln_cfg_t cc = *c;
        memset(&s, 0, sizeof(s));
        sim_kiln_reset(&s, &cc);
        if (!sim_kiln_steady_state(&cc, &s, du, NULL, &r)) return -1.0f;
        if (r < t_c) lo = m; else hi = m;
    }
    float m = 0.5f * (lo + hi), du[NZ] = {m, m, m}, r = 0.0f;
    sim_kiln_state_t s;
    sim_kiln_cfg_t cc = *c;
    memset(&s, 0, sizeof(s));
    sim_kiln_reset(&s, &cc);
    if (!sim_kiln_steady_state(&cc, &s, du, NULL, &r) || fabsf(r - t_c) > 5.0f) return -1.0f;
    return m;
}

typedef struct {
    int today, acc, forced;      /* first trip time (s), -1 none */
    int t_pico;                  /* first second a working neighbour reads >= 1300 C (Pico S1 / zone max), -1 none */
    int t_s8;                    /* first second a working neighbour rises > 33.3 C/min over 60 s (Pico S8), -1 none */
    float zone_c, nb_c;          /* true welded-zone reading and hottest neighbour reading at the end */
} wres_t;

typedef struct {
    int trips_today, trips_acc, trips_forced;
} hres_t;

static int g_N = 600, g_W = 60, g_SET = 45;
static bool g_payback;
static bool g_p2;      /* phase 2: the real ridethru_window module (replaces the design-b prototype) */
static float g_r1h;
static int g_weld_t;        /* >0: the weld appears at this second instead of at t=0 */
static int g_first_win_end; /* first second a forced window closed (phase 2 passes) */
static float g_zr[100000];  /* true reading of the ride-through zone per second of the last run */

/* Natural schedule of the relay at duty d: longest continuous commanded-off stretch and shortest on stretch, seconds (steady state, 2 h). */
static void schedule(float d, int *longest_off, int *shortest_on)
{
    heater_output_cfg_t hc = {.window_ms = HEATER_DEFAULT_WINDOW_MS, .min_on_ms = HEATER_DEFAULT_MIN_ON_MS, .min_off_ms = HEATER_DEFAULT_MIN_OFF_MS};
    heater_output_state_t hs;
    heater_output_reset(&hs);
    int off = 0, on = 0, lo = 0, so = 1 << 30;
    for (int t = 0; t < 7200; t++) {
        if (heater_output_duty(&hs, &hc, d, 1000u)) { if (off > lo) lo = off; off = 0; on++; }
        else { if (on && t > 120 && on < so) so = on; on = 0; off++; }
    }
    if (off > lo) lo = off;
    *longest_off = lo; *shortest_on = so == (1 << 30) ? 0 : so;
}

/* one pass. weld: relay physically stuck on (detectors evaluated). !weld: healthy zone; apply_forced makes design (b) drive the plant. */
static float run(const sim_kiln_cfg_t *base, float T, float d, bool weld, float tau_ct, int horizon, bool apply_forced, wres_t *w, hres_t *h)
{
    sim_kiln_cfg_t c = *base;
    sim_kiln_state_t s;
    memset(&s, 0, sizeof(s));
    sim_kiln_reset(&s, &c);
    float hd = hold_duty(&c, T);
    float du0[NZ] = {hd, hd, hd};
    sim_kiln_set_steady(&s, &c, du0);
    if (weld && g_weld_t <= 0) sim_kiln_inject_fault(&s, &c, RT, SIM_ZONE_FAULT_RELAY_WELDED);
    g_first_win_end = -1;
    bool prev_open = false;
    heater_output_cfg_t hc = {.window_ms = HEATER_DEFAULT_WINDOW_MS, .min_on_ms = HEATER_DEFAULT_MIN_ON_MS, .min_off_ms = HEATER_DEFAULT_MIN_OFF_MS};
    heater_output_state_t hs;
    heater_output_reset(&hs);
    thermal_guard_state_t gs;
    thermal_guard_reset(&gs);
    ridethru_win_t win;
    ridethru_win_reset(&win);
    if (w) { memset(w, 0, sizeof(*w)); w->today = w->acc = w->forced = w->t_pico = w->t_s8 = -1; }
    if (h) memset(h, 0, sizeof(*h));
    float ct = 0.0f;
    int off_run = 0, on_run = 0;
    float debt_s = 0.0f;
    unsigned char ring[ACC_WIN_S];
    memset(ring, 0, sizeof(ring));
    int ring_sum = 0, forced_left = 0, forced_age = 0, flagged_prev = 0, flag_cnt = 0, n_sample = 0, t_next = g_N;
    static float nbh[100000];
    for (int t = 1; t <= horizon; t++) {
        float d_eff = d;
        if (g_p2) d_eff = ridethru_win_render_duty(&win, d);
        bool relay = heater_output_duty(&hs, &hc, d_eff, 1000u);
        bool cmd_on = relay;
        bool hold = false;
        if (g_p2) {
            ridethru_win_in_t wi = {.running = true, .tripped = false, .ct_ok = true, .ct_below = ct < CT_THR_A, .nat_on = relay, .d = d, .dt_s = 1.0f};
            wi.window_ms = 60000u; wi.min_on_ms = 10000u; wi.min_off_ms = 2000u;
            ridethru_win_band(60000u, 10000u, 2000u, &wi.d_min, &wi.d_max);
            hold = ridethru_win_step(&win, &wi);
            if (hold) cmd_on = false;
        }
        (void)on_run; (void)debt_s; (void)t_next; (void)flagged_prev; (void)n_sample; (void)flag_cnt; (void)forced_age; (void)forced_left;
        if (weld && g_weld_t > 0 && t == g_weld_t) sim_kiln_inject_fault(&s, &c, RT, SIM_ZONE_FAULT_RELAY_WELDED);
        if (g_p2) { const bool open = win.left_s > 0.0f; if (prev_open && !open && g_first_win_end < 0) g_first_win_end = t; prev_open = open; }
        float du[NZ] = {d, ((apply_forced ? cmd_on : relay) ? 1.0f : 0.0f), d};
        sim_kiln_step(&s, &c, du, 1.0f);
        g_zr[t] = sim_kiln_reading_c(&s, &c, RT);
        if (t == 3600) g_r1h = sim_kiln_reading_c(&s, &c, RT);
        bool phys_on = (weld && (g_weld_t <= 0 || t >= g_weld_t)) ? true : (apply_forced ? cmd_on : relay);
        ct += ((phys_on ? CT_ON_A : 0.0f) - ct) * (1.0f - expf(-1.0f / tau_ct));
        /* TODAY: the real guard 3 CT path with the executor's relay_held_off */
        thermal_guard_input_t in;
        memset(&in, 0, sizeof(in));
        in.measurement_c = NAN; in.dt_s = 1.0f;
        in.commanded_duty = d;
        in.relay_held_off = (d > 0.0f && d * 60.0f < 10.0f) || hold;
        in.ct_evidence = true; in.ct_current_a = ct; in.ct_weld_threshold_a = CT_THR_A;
        if (thermal_guard_ct_tick(&gs, &in)) {
            if (w && !g_p2 && w->today < 0) w->today = t;
            if (w && g_p2 && w->forced < 0) w->forced = t;
            if (h && !g_p2) h->trips_today++;
            if (h && g_p2) h->trips_forced++;
            thermal_guard_reset(&gs);
        }
        /* ACC (a) */
        int slot = t % ACC_WIN_S;
        if (!cmd_on) {
            off_run++;
            int flag = (off_run > ACC_SKIP_S && ct >= CT_THR_A) ? 1 : 0;
            ring_sum += flag - ring[slot]; ring[slot] = (unsigned char)flag;
        } else {
            off_run = 0;
            ring_sum -= ring[slot]; ring[slot] = 0;
        }
        if (ring_sum >= ACC_NEED_S) {
            if (w && w->acc < 0) w->acc = t;
            if (h) h->trips_acc++;
            memset(ring, 0, sizeof(ring)); ring_sum = 0;
        }
        if (w) {
            float nb = fmaxf(sim_kiln_reading_c(&s, &c, 0), sim_kiln_reading_c(&s, &c, 2));
            nbh[t] = nb;
            if (nb >= 1300.0f && w->t_pico < 0) w->t_pico = t;
            if (t > 60 && w->t_s8 < 0 && nb - nbh[t - 60] > 33.3f) w->t_s8 = t;
            w->nb_c = nb;
            w->zone_c = sim_kiln_reading_c(&s, &c, RT);
        }
    }
    return sim_kiln_reading_c(&s, &c, RT);
}

int main(void)
{
    const char *presets[3] = {"size_3h_3z", "size_6h_3z", "owner_real"};
    const char *pn[3] = {"medium", "large", "owner_real"};
    int horizon = getenv("KILN_RTCT_HORIZON_S") ? atoi(getenv("KILN_RTCT_HORIZON_S")) : 7200;
    if (horizon > 99999) horizon = 99999;
    printf("== schedule: 60 s window, 10 s min-on floor, 2 s min-off\nduty  longest_off_s  shortest_on_s  n_to_collect_90s\n");
    for (int k = 0; k < 7; k++) {
        int lo, so;
        schedule(kD[k], &lo, &so);
        printf("%.2f  %3d  %3d\n", (double)kD[k], lo, so);
    }
    { int lo, so; schedule(0.10f, &lo, &so); printf("0.10  %3d  %3d (held off whole window: relay_held_off arms the path)\n", lo, so); }
    for (int p = 0; p < 3; p++) {
        sim_kiln_cfg_t c;
        memset(&c, 0, sizeof(c));
        if (!make(presets[p], &c)) { printf("no preset %s\n", presets[p]); return 1; }
        printf("== %s (%s) weld of the ride-through zone at t=0, horizon %d s, hold duty at T: ", pn[p], presets[p], horizon);
        for (int ti = 0; ti < 3; ti++) printf("%.0fC=%.2f ", (double)kT[ti], (double)hold_duty(&c, kT[ti]));
        printf("\nT    duty  today  accA  phase2   | t_pico  t_s8  extra_C@1h extra_C@end  zone_end nb_end (-1 = never within horizon)\n");
        float dd[9] = {0.10f, 0.15f, 0.3f, 0.5f, 0.7f, 0.8f, 0.9f, 0.95f, 1.0f};
        for (int ti = 0; ti < 3; ti++) {
            for (int k = 0; k < 9; k++) {
                wres_t w, w2;
                g_p2 = false;
                run(&c, kT[ti], dd[k], true, 10.0f, horizon, false, &w, NULL);
                float w1 = g_r1h;
                g_p2 = true;
                run(&c, kT[ti], dd[k], true, 10.0f, horizon, true, &w2, NULL);
                g_p2 = false;
                float tw = run(&c, kT[ti], dd[k], false, 10.0f, horizon, false, NULL, NULL);
                float t1 = g_r1h;
                printf("%4.0f %.2f %6d %5d %6d   | %6d %5d %9.0f %9.0f %8.0f %6.0f\n", (double)kT[ti], (double)dd[k], w.today, w.acc, w2.forced, w.t_pico, w.t_s8, (double)(w1 - t1), (double)(w.zone_c - tw), (double)w.zone_c, (double)w.nb_c);
            }
        }
        printf("healthy zone, false trips in 2 h (today/accA/phase2) per tau_ct, T=1000 C\n");
        float taus[5] = {10.0f, 20.0f, 25.0f, 30.0f, 35.0f};
        for (int k = 0; k < 7; k++) {
            printf("duty %.2f:", (double)kD[k]);
            for (int q = 0; q < 5; q++) {
                hres_t h, h2;
                g_p2 = false;
                run(&c, 1000.0f, kD[k], false, taus[q], 7200, false, NULL, &h);
                g_p2 = true;
                run(&c, 1000.0f, kD[k], false, taus[q], 7200, true, NULL, &h2);
                printf("  tau%.0f:%d/%d/%d", (double)taus[q], h.trips_today, h.trips_acc, h2.trips_forced);
            }
            printf("\n");
        }
        float dh = hold_duty(&c, 1000.0f);
        printf("phase 2 heat cost: zone reading with windows+payback minus without (C; + = hotter = over-fire sign) at 20 min / 1 h / 2 h, T=1000 C\n");
        float dl[8] = {0.3f, 0.5f, 0.7f, 0.8f, 0.9f, 0.94f, 1.0f, dh};
        for (int k = 0; k < 8; k++) {
            printf("duty %.2f:", (double)dl[k]);
            int Hs[3] = {1200, 3600, 7200};
            for (int q = 0; q < 3; q++) {
                g_p2 = false;
                float r0 = run(&c, 1000.0f, dl[k], false, 10.0f, Hs[q], false, NULL, NULL);
                g_p2 = true;
                float r1 = run(&c, 1000.0f, dl[k], false, 10.0f, Hs[q], true, NULL, NULL);
                printf(" %+.2f", (double)(r1 - r0));
            }
            printf("\n");
        }
        printf("worst case: weld injected right after the first window closed (1 s after), phase 2; extra = welded zone minus healthy twin at the detection second\n");
        printf("T    duty  window_end_s  detected_after_s  extra_C_at_detection\n");
        float wd[5] = {0.3f, 0.5f, 0.7f, 0.8f, 0.9f};
        float wt[2] = {1000.0f, 1250.0f};
        for (int q = 0; q < 2; q++) for (int k = 0; k < 5; k++) {
            wres_t w2;
            g_p2 = true; g_weld_t = 0;
            run(&c, wt[q], wd[k], false, 10.0f, 4000, true, NULL, NULL);
            int we = g_first_win_end;
            static float twin[100000];
            memcpy(twin, g_zr, sizeof(float) * 4001);
            g_weld_t = we + 1;
            run(&c, wt[q], wd[k], true, 10.0f, 7200, true, &w2, NULL);
            g_weld_t = 0;
            if (w2.forced < 0) { printf("%4.0f %.2f %6d  not detected\n", (double)wt[q], (double)wd[k], we); continue; }
            printf("%4.0f %.2f %6d %10d %14.1f\n", (double)wt[q], (double)wd[k], we, w2.forced - (we + 1), (double)(g_zr[w2.forced] - (w2.forced < 4000 ? twin[w2.forced] : g_zr[w2.forced])));
        }
        fflush(stdout);
    }
    return 0;
}
