// sim_witness -- WP3 of docs/WITNESS_CONE_PLAN.md (sec 9.3): whole-firing simulations of the witness-cone
// correction logic (witness_cone / witness_trim / witness_learn / witness_hotstart / heatwork_estimator) on the S1
// big-kiln plant. Host only; no firmware behaviour is touched.
//
// HARNESS (decided in sec 9.3):
//  - Plant: sim_kiln_preset_big() (3 zones, EXCHANGE coupling, three-node zones: element E, soak-mass node L,
//    TC tip S). Zone 0 bottom, 1 middle, 2 top.
//  - Control: one real pid.c controller per zone on the plant reading plus the schedule stepper below (shared
//    ramp with a 25 C ramp lock, arrival, hold timer, trim slew per sec 4.8). NO executor: schedule, heat-work
//    and plant claims only; executor claims are the 9.2 host tests.
//  - Truth: a second heat-work integral (the estimator's Arrhenius kinetics, optionally perturbed) on nodes that
//    bracket the cones: the soak-mass node L (slow), an added passive cone node
//    dTc/dt = (0.5*E + 0.5*L - Tc)/120 s, and the TC tip S (used by W1). The pass criterion is checked on BOTH
//    L and the cone node; the observer reads one of them (the grids and single-run cases run both: @C and @L).
//  - Observer: reads the truth cone states of the chosen node; thresholds can be shifted or noisy.
//  - Corrections: the harness calls witness_trim_solve() (Hold / Trim / Trim + hold, the recommended plan is
//    always taken) with the inputs the executor would hand it and applies the result to its schedule copy through
//    witness_candidate_diff_trims_ok(). A diff-check refusal is a harness-visible failure.
//
// PASS CRITERION (unless a case states otherwise): true firing-cone F >= 0.95 at the end of the hold, and true
// guard-cone F at most (its F at the firing cone's chart point at the same finish rate) + 0.10; no zone over its
// ceiling. A MISS stops the work and is reported (plan sec 10 WP3): criteria and thresholds are never tuned here.
// A miss is listed in K_MISS[] below with its numbers so the suite stays green; K_MISS entries that start passing
// FAIL the run, so the list cannot go stale.
//
// Diagnostic environment switches (all OFF by default, never part of a criterion): WP3_VERBOSE (per-case dumps), WP3_FAILS (failing
// grid cells), WP3_D4LOG (first D4 violations), WP3_TRACE (stepper trace), WP3_KP/KI/KD (PID gains), WP3_ORACLE (fixed-hold sweep), WP3_NO_TCMIN2 (decision 68 base: no witness_tc-flag trims), WP3_NO_TCEXEC (decision 69 base: no flagged-zone ramp slew / 2x slew / follow-up look), WP3_TCEXEC_OFF=ramp,2x,fu (ablate one part).
// The WP7 duties the harness stands in for (plan sec 10 WP7 row): has_dt_cap/dt_cap copied from every non-look-again observation
// (decision 52), has_learned on zones with a learned firing (56), one learned-offset-only apply per firing before any look (56),
// recorded intervals and the learning list restarted on replaced_prev (55), scheduled_dwell_min = the profile's scheduled hold (49).
//
// The default run is already complete: every grid (W7 / W7+ / W10 / W15 / W15+ / T8 / T8+ / T8H) and every single-run case runs, W7 / W7+
// on both node variants and the single-run cases, W15 / W15+ / T8 / T8+ and LRISK once per observer node (@C cone, @L load; the id carries the
// node suffix). KILN_SIM_FULL=1 only lengthens the learning sweeps (10 firings instead of 6 / 8).
//
// HARNESS CONVENTIONS (harness choices where the plan is silent; each is a measurement convention, not a tuned
// threshold):
//  - The firing end is the end of the peak hold (heater off); truth is read there. Cooling-tail heat work is
//    not counted (as the plan's forecast and Orton's chart).
//  - The schedule's peak target is chosen so the model forecast F of the design cone (6) is exactly 1 at the end of
//    the planned schedule (hold included), so witness_select_cone_set() picks cone 6 and the nominal schedule is
//    "right" for a load that matches the TC estimate.
//  - Observations are made while dwelling in, or in the last minutes of the ramp to, the peak segment.
//  - A noisy or shifted observer's reported states are clamped monotone (a hotter cone is never reported more
//    bent than a cooler one), as the UI would not accept otherwise.
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../drivers/control/cone_table.h"
#include "../drivers/control/heatwork_estimator.h"
#include "../drivers/control/pid.h"
#include "../drivers/control/witness_cone.h"
#include "../drivers/control/witness_hotstart.h"
#include "../drivers/control/witness_learn.h"
#include "../drivers/control/witness_tc.h"
#include "../drivers/control/witness_trim.h"
#include "sim_kiln_presets.h"
#include "sim_plant.h"

#define NZ 3
#define DT_S 2.0f
#define MAXC 8           // tracked truth cones
#define PEAK_SEG 2       // index of the peak segment in the stepper's 3-segment schedule
#define CONE_TAU_S 120.0 // cone node time constant
#define CEILING_DEFAULT_C 1300.0f

// ---- result bookkeeping ----
static int g_checks = 0, g_fail = 0, g_miss = 0, g_miss_resolved = 0;
static int g_la_applies, g_la_changed; // look-again-only applies (no observed set), and those that changed the hold (decision 62: none may)

static void report(bool ok, const char *tag, const char *fmt, ...)
{
    g_checks++;
    if (ok) return;
    g_fail++;
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    printf("  FAIL [%s] %s\n", tag, buf);
}

// Known misses (reported to the coordinator): a case id whose criterion is expected NOT to hold. The case's
// aggregate `ok` is recorded through criterion(); a listed case that passes fails the run.
// Expected-fail cases with the cause class: H harness, P production, D design question (owner decides). Measured 2026-12-14 on the WP2h production
// (witness_infer_firing + dt_cap + learned start + 30 min rule + D4 ceiling under every plan); every other case gates (see the plan sec 9.3 / 12).
//   W4c@L  D: set 2 observed all-000 (+12 C) on the load node: fire F 0.824 under-fire (the 0.75 of the earlier run improved, still below 0.95; decision 52 cap)
// (W5 is no longer listed: reclassed D/EA, executor ramp-lock pacing with an aged zone; it gates what the witness controls, see case_w5)
static const char *const K_MISS[] = {"W4c@L", NULL};

static const char *g_id_sfx = ""; // "@C" / "@L": the single-run cases run once per observer node, each with its own K_MISS entry

static bool is_known_miss(const char *id)
{
    for (int i = 0; K_MISS[i]; i++)
        if (strcmp(K_MISS[i], id) == 0) return true;
    return false;
}

// Informational accumulator: every verdict() since the last criterion() call (one case) feeds the summary line printed with it.
static struct {
    int n, strict, obs, over;
    double fire[600];
} g_acc;

static int cmp_dbl(const void *a, const void *b)
{
    const double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y);
}

static void acc_print(const char *id)
{
    if (!g_acc.n) return;
    const int n = g_acc.n < 600 ? g_acc.n : 600;
    qsort(g_acc.fire, (size_t)n, sizeof g_acc.fire[0], cmp_dbl);
    printf("  info [%s] observer-node (gating) pass %d/%d, both-nodes (info) pass %d/%d; firing F min %.3f median %.3f max %.3f; over-fire cells %d\n", id,
           g_acc.strict, g_acc.n, g_acc.obs, g_acc.n, g_acc.fire[0], g_acc.fire[n / 2], g_acc.fire[n - 1], g_acc.over);
    memset(&g_acc, 0, sizeof g_acc);
}

// One case-level criterion verdict (`ok` = the plan's pass criterion held).
static void criterion(const char *id_in, bool ok, const char *fmt, ...)
{
    char idb[48];
    snprintf(idb, sizeof idb, "%s%s", id_in, g_id_sfx);
    const char *id = idb;
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    g_checks++;
    acc_print(id);
    if (is_known_miss(id)) {
        if (ok) {
            g_fail++;
            g_miss_resolved++;
            printf("  FAIL [%s] listed as a known MISS but now passes: %s\n", id, buf);
        } else {
            g_miss++;
            printf("  MISS [%s] (reported, expected) %s\n", id, buf);
        }
        return;
    }
    if (!ok) {
        g_fail++;
        printf("  FAIL [%s] %s\n", id, buf);
    } else {
        printf("  ok   [%s] %s\n", id, buf);
    }
}

// A case the owner accepted as a risk: the numbers are printed, nothing gates (the invariants beside it still do).
static void report_only(const char *id_in, const char *fmt, ...)
{
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    char idb[48];
    snprintf(idb, sizeof idb, "%s%s", id_in, g_id_sfx);
    acc_print(idb);
    printf("  info [%s] REPORT ONLY (accepted risk, owner 2026-12-14): %s\n", idb, buf);
}

static bool full_run(void) { return getenv("KILN_SIM_FULL") != NULL; }

// ---- cone helpers ----
static int cone_idx(const char *label)
{
    for (int i = 0; i < cone_table_count(); i++)
        if (strcmp(cone_table_get(i)->cone_label, label) == 0) return i;
    return -1;
}

static int neigh(int idx, int k)
{
    for (int i = 0; i < k && idx >= 0; i++) idx = witness_neighbour_cone(idx, +1);
    return idx;
}

static double model_k_h(int cone, double temp_c)
{
    if (temp_c < HEATWORK_MIN_TEMP_C) return 0.0;
    return exp(HEATWORK_KINETICS[cone].ln_a_per_hr - HEATWORK_KINETICS[cone].e_j_mol / (HEATWORK_R_J_MOL_K * (temp_c + HEATWORK_C_TO_K)));
}

// Model F of `cone` after a ramp at rate (C/hr) from 400 C to t_end_c: midpoint integration in 0.25 C steps with a fractional last step (continuous in t_end_c).
static double ramp_f(int cone, double rate, double t_end_c)
{
    double f = 0.0, t = 400.0;
    for (; t + 0.25 <= t_end_c; t += 0.25) f += model_k_h(cone, t + 0.125) * 0.25 / rate;
    if (t < t_end_c) f += model_k_h(cone, 0.5 * (t + t_end_c)) * (t_end_c - t) / rate;
    return f;
}

// Chart temperature of `cone` at `rate`: where its own 400 C ramp reaches F = 1 (linear interpolation inside the last step, so no step-quantisation bias).
static double chart_temp(int cone, double rate)
{
    double f = 0.0, t = 400.0;
    while (t < 1700.0) {
        const double df = model_k_h(cone, t + 0.125) * 0.25 / rate;
        if (f + df >= 1.0) return t + 0.25 * (1.0 - f) / df;
        f += df;
        t += 0.25;
    }
    return t;
}

// ---- equivalent-cone scale (owner 2026-12-14, reading 66) ----
// A firing is judged by how far its achieved heat work sits from the target cone, in cones: the offset is 0 at the firing cone's chart point and +1 / -1 at the
// whole-cone neighbour above / below, linear in temperature between (the chart temperature of a cone at `rate` = where its own 400 C ramp reaches F = 1).
#define CONE_BAND 0.35 // a cell passes when its achieved equivalent cone is within +/-CONE_BAND cone of the target, either side
#define CONE_OVER_FAR 0.50 // no cell may sit beyond +0.50 cone over (the accepted residual, reading 66)
#define W15_MAX_OVER 3 // accepted residual (reading 66, from W15 / reading 65 in cone terms): at most this many cells more than CONE_BAND over
// Temperature (C) at which the 400 C ramp at `rate` of `cone` reaches model F = f (bisection; 400 .. 1700 C).
static double temp_for_f(int cone, double rate, double f)
{
    double lo = 400.0, hi = 1700.0;
    for (int i = 0; i < 40; i++) {
        const double m = 0.5 * (lo + hi);
        if (ramp_f(cone, rate, m) < f) lo = m; else hi = m;
    }
    return 0.5 * (lo + hi);
}
// Equivalent-cone offset of the temperature `te` for the firing cone `fire` at finish rate `rate` (hotter neighbour above, cooler below; clamped to +/-9 at
// the ends of the cone table).
static double cone_offset_of_temp(int fire, double rate, double te)
{
    const double t0 = chart_temp(fire, rate);
    if (te >= t0) {
        const int n = witness_neighbour_cone(fire, +1);
        return n < 0 ? 9.0 : (te - t0) / (chart_temp(n, rate) - t0);
    }
    const int n = witness_neighbour_cone(fire, -1);
    return n < 0 ? -9.0 : (te - t0) / (t0 - chart_temp(n, rate));
}
// Equivalent-cone offset of an observed firing-cone F (pure): T_eq = the temperature where the firing cone's model F from a 400 C ramp at the firing's finish
// rate equals f, then cone_offset_of_temp(). f <= 0 -> -9 (nothing fired), f beyond the F at 1700 C -> +9.
static double cone_offset(int fire, double rate, double f)
{
    if (!(f > 0.0)) return -9.0;
    if (ramp_f(fire, rate, 1700.0) < f) return 9.0;
    const double o = cone_offset_of_temp(fire, rate, temp_for_f(fire, rate, f));
    return o < -9.0 ? -9.0 : (o > 9.0 ? 9.0 : o); // a tiny positive F would otherwise read far below the table (1e-9 gave -11.7)
}

// The criterion's guard bound: guard F at the firing cone's chart point at `rate`, plus 0.10.
static double guard_limit(int fire, int guard, double rate)
{
    return ramp_f(guard, rate, chart_temp(fire, rate)) + 0.10;
}

// 60 C/hr model chart temperature (K) of a cone, for the E perturbation refit.
static double chart_k60(int cone) { return chart_temp(cone, 60.0) + HEATWORK_C_TO_K; }

// ---- schedule design: peak target so the model forecast F of `design` at the end of the plan is 1 ----
static void plan_segs(double peak, double rate, double hold, witness_seg_t out[3])
{
    out[0] = (witness_seg_t){600.0f, 200.0f, 0.0f};
    out[1] = (witness_seg_t){(float)(peak - 100.0), 100.0f, 0.0f};
    out[2] = (witness_seg_t){(float)peak, (float)rate, (float)hold};
}

static double forecast_end_f(int cone, double peak, double rate, double hold)
{
    witness_seg_t s[3];
    plan_segs(peak, rate, hold, s);
    witness_fc_in_t in;
    memset(&in, 0, sizeof in);
    in.seg = s;
    in.n = 3;
    in.start_c = 20.0f;
    in.peak_idx = 2;
    in.peak_hold_min = (float)hold;
    in.fast_rate_c_hr = 60.0f;
    return witness_forecast_f(cone, 0.0, 0.0, 0.0, &in);
}

static double design_peak(int cone, double rate, double hold)
{
    double lo = 900.0, hi = 1500.0;
    for (int i = 0; i < 50; i++) {
        double m = 0.5 * (lo + hi);
        if (forecast_end_f(cone, m, rate, hold) < 1.0) lo = m; else hi = m;
    }
    return 0.5 * (lo + hi);
}

// ---- case configuration ----
typedef enum { EV_RAMP, EV_HOLD_FRAC } ev_kind_t;

typedef struct {
    ev_kind_t kind;
    double val;           // EV_RAMP: minutes before the shared setpoint reaches the peak; EV_HOLD_FRAC: fraction of the (current) hold
    unsigned mask;        // zones whose sets are observed
    int misread_firing;   // 0 none; else added to the reported firing-cone state (clamped), e.g. -2
    bool force_firing_down; // report the firing (and guide) cone Down regardless of truth (W9)
    unsigned misread_mask;  // zones the misread_firing applies to (0 = every requested zone)
    unsigned upright_mask;  // zones whose three cones are all reported Upright at this look regardless of truth (false-flag grid FF)
} ev_t;

typedef struct {
    // plant
    float load_mult, coupling_ratio;
    float weak[NZ];
    float tc_off[NZ];
    float ceiling_c[NZ];
    float cross_zone_max_delta_c;
    // schedule
    int design_cone;      // cone the schedule is designed for (F_end = 1)
    float finish_rate;
    int hold_min;         // working hold at firing start
    int design_hold_min;  // hold the peak target / cone set are designed for (default: hold_min)
    int origin_hold_min;  // origin hold (live-edit record); headroom = 120 - max(0, hold - origin)
    float peak_override_c;
    float mid_mult;       // middle zone load mass multiplier on top of load_mult (0 = none): the T8H grid
    // truth
    float hold_div, e_scale;
    // sets
    int nsets;
    int set_zone[NZ];
    int pinned_zone;      // -1 all sets drive
    int placed_off;       // physical cones are this many cone numbers hotter than shown
    // observer
    int obs_node;         // 0 cone node, 1 load node, 2 tip node
    float thr_shift;
    float noise_p;
    unsigned noise_seed;
    // observation plan
    ev_t ev[6];
    int nev;
    bool force_plan;      // take plan force_plan_kind regardless of the recommendation
    int force_plan_kind;
    bool allow_trim;      // false: the solver is fed trim limits that forbid positive trims (Hold only)
    bool model_identified;// ff_k_dc / coupling known (false: 0.5 fallback)
    bool learn_big_first; // first observation of the firing accepts a big learning step
    float restart_at_c;   // > 0: estimator and witness record restart (hot start) when the shared setpoint passes this
    bool stall_middle;
    bool step_peak;       // WP11: the peak segment is a step (ramp rate 0): the setpoint jumps to the peak and the looks trigger on the lagging zone's temperature
    bool step_no_stretch; // WP11: the step peak with ramp assist (stretch) OFF: only the 25 C ramp lock holds the schedule (a hold-0 step ends at peak - 25: no late look window)
} fcfg_t;

typedef struct {
    double l[NZ];     // learned offsets L_z (persist across firings)
    int n[NZ];
    double undo[NZ];
} learned_t;

typedef struct {
    bool fired;
    int ev_idx;
    const char *refusal;       // "" when none
    bool anchoring_only;
    bool changed;
    int plan;                  // -1 none
    int dwell_old, dwell_new;
    double dt[NZ];
    bool observed_zone[NZ];
    bool diff_rejected;
    double r_need, r_cap;
    int limited_by;
    int recommended;           // solver's recommended plan kind (-1 none)
    int r_need_zone, r_cap_zone;
    int true_state_firing[NZ]; // observer's reported firing-cone state per requested zone (-1 not requested)
    int states[NZ][3];         // reported states per requested zone (guide, firing, guard)
    double f_seen[NZ][3];      // truth F the observer read
    bool trim_possible;        // a Trim or Trim + hold plan was valid
    bool look_again[NZ];
    double l_after[NZ], l_target[NZ]; // L right after this observation's learning step, and its target
    bool hold_valid;           // the Hold plan was valid (offered)
    bool fallback_bounded;     // nothing recommended: the bounded (guard-capped / 60 min) Hold lengthening was applied
    bool dwelling;
    double rem_min;            // remaining hold (min) before this apply (T6: tells a decision-49 withdrawal from an ahead-set shortening)
} obs_log_t;

typedef struct {
    bool ran_ok;               // plant sane (no substep cap / delay truncation) and the peak reached
    int dwell_final, dwell_origin;
    int added_min;
    double t_end_s;
    double trim_final[NZ];
    // truth at the firing end: [zone][node: 0 cone,1 load,2 tip]: firing and guard cone F (displayed cones)
    double f_fire[NZ][3], f_guard[NZ][3];
    double f_est_fire[NZ];     // estimator's firing-cone F at the end
    double max_c;
    bool over_ceiling;
    obs_log_t log[8];
    int nlog;
    int nfollow; // decision 69: follow-up looks scheduled
    double dt_true_end[NZ];    // offset of the firing cone, estimator vs truth (cone node), at the end
    double nb_rise[NZ];        // mean reading above the peak target over the last 10 min of the hold
    double peak_c, hold_t_s;
    int fire_cone, guard_cone, guide_cone;
    double tip_lag_c;
    bool no_set_cone;
    double lz_before[NZ];
    double err_rms[NZ];       // reading error vs the zone setpoint while the shared setpoint is within 20 C of the peak or holding
    double e_span[NZ];        // element node max-min over the same window
    double node_start[NZ][5]; // at dwell start: E, L, cone node, S, reading
    double node_end[NZ][5];
    // gated D4 invariant (diagnosis sec 4): applies where dwell_old > scheduled && r_cap < r_now && ceil <= dwell_old - 3
    int d4_events, d4_viol, d4_viol_log;
    int pre_applies, pre_changed; // learned-offset-only (decision 56) applies and those that changed the hold
    int pre_added_min;            // minutes the learned-offset-only apply added before any look
    double pre_rneed, pre_rcap;   // that apply's r_need / r_cap (min from the hold solve)
    int nadd_max;                   // applies limited by add_max (decisions 53, 59)
    int nint_end[NZ];             // recorded intervals per zone at the end (decision 55: restarted at a replacing look)
    int nrepl[NZ];                // replaced_prev answers per zone
    int nobs_after_repl[NZ];      // non-look-again observations since (and including) the last replacing look
} fres_t;


// ---- plant cache and gains ----
#define FF_N 14 // hold-duty table: 100 C steps from 0 to 1300 C
typedef struct {
    float load, coupling, midm;
    bool valid;
    bool ff_ok;
    float ff[NZ][FF_N]; // steady hold duty per zone at reading 100*k C (healthy plant): the feedforward the executor has
    sim_kiln_cfg_t cfg;
} cfg_cache_t;

static bool hold_duties(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *st, double target, float duty[NZ]);

static float g_mid_mult; // set by run_firing from fcfg_t.mid_mult
static cfg_cache_t *get_entry(float load, float coupling)
{
    static cfg_cache_t cache[12];
    static int next = 0;
    for (int i = 0; i < 12; i++)
        if (cache[i].valid && cache[i].load == load && cache[i].coupling == coupling && cache[i].midm == g_mid_mult) return &cache[i];
    sim_kiln_big_params_t bp;
    sim_kiln_big_params_default(&bp);
    bp.load_mass_mult = load;
    bp.coupling_ratio = coupling;
    cfg_cache_t *e = &cache[next];
    next = (next + 1) % 12;
    memset(e, 0, sizeof *e);
    if (!sim_kiln_preset_big(&bp, &e->cfg)) return NULL;
    if (g_mid_mult > 0.0f) e->cfg.zone[1].plant.load_mass_mult = load * g_mid_mult;
    e->midm = g_mid_mult;
    e->load = load;
    e->coupling = coupling;
    e->valid = true;
    return e;
}

static const sim_kiln_cfg_t *get_cfg(float load, float coupling)
{
    cfg_cache_t *e = get_entry(load, coupling);
    return e ? &e->cfg : NULL;
}

// Feedforward duty at a setpoint (the model the executor identified: the healthy plant).
static float ff_duty(cfg_cache_t *e, int z, double sp)
{
    if (!e->ff_ok) {
        sim_kiln_state_t st;
        sim_kiln_cfg_t tmp = e->cfg;
        sim_kiln_reset(&st, &tmp);
        for (int k = 1; k < FF_N; k++) {
            float d[NZ];
            if (!hold_duties(&tmp, &st, 100.0 * k, d)) for (int i = 0; i < NZ; i++) d[i] = 0.5f;
            for (int i = 0; i < NZ; i++) e->ff[i][k] = d[i];
        }
        for (int i = 0; i < NZ; i++) e->ff[i][0] = 0.0f;
        e->ff_ok = true;
    }
    if (sp <= 0.0) return 0.0f;
    const int k = (int)(sp / 100.0);
    if (k >= FF_N - 1) return e->ff[z][FF_N - 1];
    const double f = sp / 100.0 - k;
    return (float)(e->ff[z][k] * (1.0 - f) + e->ff[z][k + 1] * f);
}

// Steady-state hold duties for a reading `target` on every zone (Gauss-Seidel on bisection).
static bool hold_duties(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *st, double target, float duty[NZ])
{
    for (int i = 0; i < NZ; i++) duty[i] = 0.7f;
    for (int outer = 0; outer < 4; outer++) {
        for (int z = 0; z < NZ; z++) {
            float lo = 0.0f, hi = 1.0f;
            for (int it = 0; it < 14; it++) {
                duty[z] = 0.5f * (lo + hi);
                float rd[NZ];
                if (!sim_kiln_steady_state(cfg, st, duty, NULL, rd)) return false;
                if (rd[z] < (float)target) lo = duty[z]; else hi = duty[z];
            }
            duty[z] = 0.5f * (lo + hi);
        }
    }
    return true;
}

typedef struct {
    bool ok;
    float duty[NZ];
    float g[NZ][NZ]; // g[i][j] = d reading_i / d duty_j (C per duty) at the hold
} ffmodel_t;

static void ffmodel_build(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *st, double peak, ffmodel_t *m)
{
    memset(m, 0, sizeof *m);
    if (!hold_duties(cfg, st, peak, m->duty)) return;
    const float h = 0.02f;
    for (int j = 0; j < NZ; j++) {
        float dp[NZ], dm[NZ], rp[NZ], rm[NZ];
        memcpy(dp, m->duty, sizeof dp);
        memcpy(dm, m->duty, sizeof dm);
        dp[j] += h;
        dm[j] -= h;
        if (!sim_kiln_steady_state(cfg, st, dp, NULL, rp) || !sim_kiln_steady_state(cfg, st, dm, NULL, rm)) return;
        for (int i = 0; i < NZ; i++) m->g[i][j] = (rp[i] - rm[i]) / (2.0f * h);
    }
    m->ok = true;
}

// Coupling ratio at which a trim on the middle zone lifts its neighbours by g (uncontrolled, fixed duty).
static float coupling_for_g(double peak, double g_target)
{
    float lo = 0.1f, hi = 10.0f;
    for (int it = 0; it < 14; it++) {
        const float m = 0.5f * (lo + hi);
        const sim_kiln_cfg_t *cfg = get_cfg(1.0f, m);
        sim_kiln_state_t st;
        sim_kiln_cfg_t tmp = *cfg;
        sim_kiln_reset(&st, &tmp);
        ffmodel_t f;
        ffmodel_build(cfg, &st, peak, &f);
        const double g = f.ok ? 0.5 * (f.g[0][1] / f.g[1][1] + f.g[2][1] / f.g[1][1]) : 0.0;
        if (g < g_target) lo = m; else hi = m;
    }
    return 0.5f * (lo + hi);
}

// Weak-element fraction of zone 1 at which full power holds the middle `shortfall` C below the target.
static float weak_for_shortfall(const sim_kiln_cfg_t *cfg, double peak, double shortfall)
{
    sim_kiln_state_t st;
    sim_kiln_cfg_t tmp = *cfg;
    sim_kiln_reset(&st, &tmp);
    float duty[NZ];
    if (!hold_duties(cfg, &st, peak, duty)) return 1.0f;
    float lo = 0.3f, hi = 1.0f;
    for (int it = 0; it < 16; it++) {
        const float w = 0.5f * (lo + hi);
        sim_kiln_state_t s2;
        sim_kiln_reset(&s2, &tmp);
        sim_kiln_inject_element_weak(&s2, &tmp, 1, w);
        float d[NZ] = {duty[0], 1.0f, duty[2]}, rd[NZ];
        if (!sim_kiln_steady_state(&tmp, &s2, d, NULL, rd)) return 1.0f;
        if (rd[1] < (float)(peak - shortfall)) lo = w; else hi = w;
    }
    return 0.5f * (lo + hi);
}

// ---- engine ----
typedef struct {
    int slot_cone[MAXC];
    int nslots;
    int slot_of[CONE_TABLE_COUNT];
    double e[MAXC], lna[MAXC];
} slots_t;

static void slots_build(slots_t *s, int guide, int guard, int off_k, float e_scale)
{
    memset(s, 0, sizeof *s);
    for (int i = 0; i < CONE_TABLE_COUNT; i++) s->slot_of[i] = -1;
    int c = guide;
    const int top = neigh(guard, off_k);
    while (c >= 0 && s->nslots < MAXC) {
        s->slot_of[c] = s->nslots;
        s->slot_cone[s->nslots++] = c;
        if (c == top) break;
        c = witness_neighbour_cone(c, +1);
    }
    for (int i = 0; i < s->nslots; i++) {
        const int cc = s->slot_cone[i];
        const double e0 = HEATWORK_KINETICS[cc].e_j_mol;
        const double e1 = e0 * (double)e_scale;
        s->e[i] = e1;
        // lnA refit so the 60 C/hr chart temperature stays put: add ln(E'/E) + (E'-E)/(R T60).
        s->lna[i] = HEATWORK_KINETICS[cc].ln_a_per_hr + log(e1 / e0) + (e1 - e0) / (HEATWORK_R_J_MOL_K * chart_k60(cc));
    }
}

// Observed state from a truth F with shifted thresholds.
static witness_state_t shifted_state(double f, double shift)
{
    if (!(f >= 0.0)) return WITNESS_UPRIGHT;
    if (f >= WITNESS_F_DOWN + shift) return WITNESS_DOWN;
    if (f >= WITNESS_F_HALF + shift) return WITNESS_HALF;
    if (f >= WITNESS_F_STARTING + shift) return WITNESS_STARTING;
    return WITNESS_UPRIGHT;
}

static unsigned lcg(unsigned *s)
{
    *s = *s * 1664525u + 1013904223u;
    return *s >> 8;
}

#define RING 300 // 600 s of 2 s samples
typedef struct {
    float rd[NZ][RING];
    float du[NZ][RING];
    int head, count;
} rings_t;

static double ring_mean(const float *a, const rings_t *r, int n)
{
    if (r->count == 0) return 0.0;
    if (n > r->count) n = r->count;
    double s = 0.0;
    for (int i = 1; i <= n; i++) s += a[(r->head - i + RING) % RING];
    return s / n;
}

// Everything the witness record would hold, per firing.
typedef struct {
    bool placed[NZ];
    bool observed[NZ];
    double dt_use[NZ];
    bool anchored[NZ];
    double tx[NZ];
    double d_f[NZ][WITNESS_SET_CONES]; // anchoring deltas of F/S per zone and role (guide, firing, guard)
    double d_s[NZ][WITNESS_SET_CONES];
    bool hot_start;
    double lz0[NZ];
    bool l_updated[NZ];
    int added;                 // lengthening minutes spent
    int headroom0;
    bool has_cap[NZ];          // decision 52: the caller copies witness_inference_t.dt_cap to witness_zone_in_t while the intersection stands
    double cap[NZ];
    // decision 68 (min2): zone flagged behind (BEHIND or UPRIGHT_LB, not zones_differ) at any look of the firing: the only latch (the WP7 duty)
    bool tc_odd[NZ];
    bool pre_done;             // WP7 note: at most ONE learned-offset-only adjustment per firing
} wrec_t;

static void make_profile(profile_t *p, const double target[3], const double rate[3], int dwell_peak)
{
    memset(p, 0, sizeof *p);
    p->zone_mask = 0x7;
    p->segment_count = 4;
    for (int i = 0; i < 3; i++) {
        p->segments[i].target_c = (float)target[i];
        p->segments[i].ramp_c_per_hr = (float)rate[i];
        p->segments[i].dwell_min = (uint16_t)(i == PEAK_SEG ? dwell_peak : 0);
        p->segments[i].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    }
    p->segments[3].target_c = 20.0f;
    p->segments[3].ramp_c_per_hr = 0.0f;
    p->segments[3].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    strcpy(p->name, "sim_witness");
}

static const char *plan_name(int k) { return k == 0 ? "hold" : (k == 1 ? "trim" : (k == 2 ? "trim+hold" : "none")); }

static profile_t g_prof_a, g_prof_b; // static: profile_t is large

// ---- zone far from its neighbours (witness_tc) report: per grid, how often witness_tc_suspect flags the right zone, by threshold ----
// Truth class of a cell (3 or more sets placed): the zone whose tc_off is furthest from the median of ALL placed zones' tc_off, by that excess:
// 0 healthy (|excess| < 10 C), 1 mild behind (TC reads high, 10..20), 2 bad behind (>= 20), 3 mild ahead (TC reads low), 4 bad ahead (<= -20).
// A cell is "hit" when the truth zone is flagged in the right direction (BEHIND or UPRIGHT_LB for a high reader, AHEAD for a low one) on any look;
// "wrong" when any zone is flagged that is not the truth zone in the right direction (healthy: any flag at all).
#define TC_NTH 5
#define TC_NCLS 5
#define TC_TH_GATE 2 // index of TH 10 in TC_TH
#define TC_HIT_MIN_PCT 85
static const double TC_TH[TC_NTH] = {6.0, 8.0, 10.0, 12.0, 15.0};
typedef struct {
    char name[40];
    int n[TC_NCLS];
    int hit[TC_NCLS][TC_NTH];
    int wrong[TC_NCLS][TC_NTH];
    int cmp_looks; // looks with >= 3 bending zones (the comparator the rule needs); a gate on "no flag" is vacuous without it
} tc_tally_t;
static tc_tally_t g_tc[64];
static int g_tc_n;
static const char *g_tc_grp = "single";
static bool g_tc_skip; // a twin run is no cell of the tc-suspect distribution
static void tc_tally(const fcfg_t *c, const bool placed[NZ], const unsigned beh[TC_NTH], const unsigned ahd[TC_NTH], int cmp_looks)
{
    if (g_tc_skip) return;
    char key[40];
    snprintf(key, sizeof key, "%s%s", g_tc_grp, g_id_sfx);
    tc_tally_t *t = NULL;
    for (int i = 0; i < g_tc_n; i++)
        if (!strcmp(g_tc[i].name, key)) t = &g_tc[i];
    if (!t && g_tc_n < 64) {
        t = &g_tc[g_tc_n++];
        snprintf(t->name, sizeof t->name, "%s", key);
    }
    if (!t) return;
    t->cmp_looks += cmp_looks;
    double all[NZ];
    int np = 0;
    for (int z = 0; z < NZ; z++)
        if (placed[z]) all[np++] = c->tc_off[z];
    int cls = 0, tz = -1;
    bool high = false;
    if (np >= 3) {
        const double med = witness_tc_median(all, np);
        double best = 0.0;
        for (int z = 0; z < NZ; z++) {
            if (!placed[z]) continue;
            const double ex = c->tc_off[z] - med;
            if (fabs(ex) > fabs(best)) best = ex, tz = z;
        }
        if (fabs(best) >= 10.0) {
            high = best > 0.0;
            cls = high ? (best >= 20.0 ? 2 : 1) : (best <= -20.0 ? 4 : 3);
        } else tz = -1;
    }
    t->n[cls]++;
    for (int k = 0; k < TC_NTH; k++) {
        const unsigned right = cls == 0 ? 0u : (high ? beh[k] : ahd[k]);
        const unsigned any = beh[k] | ahd[k];
        const bool hit = cls != 0 && (right & (1u << tz));
        t->hit[cls][k] += hit;
        t->wrong[cls][k] += cls == 0 ? any != 0 : (any & ~(hit ? (1u << tz) : 0u)) != 0;
    }
}
static void tc_report(void)
{
    static const char *const cn[TC_NCLS] = {"healthy", "mild behind", "bad behind", "mild ahead", "bad ahead"};
    for (int i = 0; i < g_tc_n; i++) {
        const tc_tally_t *t = &g_tc[i];
        printf("  info [%s] tc-suspect, cells flagged (right zone and direction / any other flag), TH 6/8/10/12/15:", t->name);
        for (int c = 0; c < TC_NCLS; c++) {
            if (!t->n[c]) continue;
            printf(" %s %d:", cn[c], t->n[c]);
            for (int k = 0; k < TC_NTH; k++) printf(" %d/%d", t->hit[c][k], t->wrong[c][k]);
            printf(";");
        }
        printf("\n");
        // Gates at TH 10: no healthy cell flagged, no wrong zone/direction on a faulty cell, the faulty zone found in 85 % or more of the cells.
        // The three-set grids and the T8 / T8L grids only (the single-set grids have no comparator and the heavy-zone T8H is not a healthy grid).
        const bool gated = !strncmp(t->name, "W7s", 3) || !strncmp(t->name, "W15s", 4) || !strncmp(t->name, "T8L", 3) || (!strncmp(t->name, "T8", 2) && strncmp(t->name, "T8H", 3));
        if (!gated) continue;
        char tg[48];
        snprintf(tg, sizeof tg, "%s:tc", t->name);
        report(t->cmp_looks > 0 && t->n[0] > 0, tg, "the healthy gate is not vacuous: %d looks with >= 3 bending zones, %d healthy cells", t->cmp_looks, t->n[0]);
        report(t->wrong[0][TC_TH_GATE] == 0, tg, "no healthy cell has a zone flagged at TH 10 (%d of %d)", t->wrong[0][TC_TH_GATE], t->n[0]);
        int nf = 0, hit = 0, wrong = 0;
        for (int c = 1; c < TC_NCLS; c++) {
            if (c == 1 || c == 3) continue; // the 10..20 C cells are reported, not gated (TH 10 is their edge)
            nf += t->n[c];
            hit += t->hit[c][TC_TH_GATE];
            wrong += t->wrong[c][TC_TH_GATE];
        }
        if (!strncmp(t->name, "T8", 2)) report(nf > 0, tg, "the T8 grid has 20 C+ faulty cells (%d)", nf);
        if (nf) {
            report(wrong == 0, tg, "no wrong zone or direction flagged in the 20 C+ cells (%d of %d)", wrong, nf);
            report(hit * 100 >= nf * TC_HIT_MIN_PCT, tg, "the faulty zone is flagged in the right direction in at least %d %% of the 20 C+ cells (%d of %d)", TC_HIT_MIN_PCT, hit, nf);
        }
    }
}

static void run_firing(const fcfg_t *c_in, learned_t *L, fres_t *r)
{
    // The late look (owner 2026-12-15) is part of the cell: obs_plan() adds it where the cell's looks are built (late_look_append), so the
    // mod / post hooks see the firing's real last look. Nothing is copied here.
    fcfg_t c_loc = *c_in;
    const fcfg_t *c = &c_loc;
    memset(r, 0, sizeof *r);
    g_mid_mult = c->mid_mult;
    cfg_cache_t *cent = get_entry(c->load_mult, c->coupling_ratio);
    if (!cent) return;
    sim_kiln_cfg_t cfg = cent->cfg;
    sim_kiln_state_t ps;
    sim_kiln_reset(&ps, &cfg);
    for (int z = 0; z < NZ; z++)
        if (c->weak[z] > 0.0f && c->weak[z] < 1.0f) sim_kiln_inject_element_weak(&ps, &cfg, z, c->weak[z]);

    const int fire = c->design_cone;
    const double rate_d = c->finish_rate;                     // the design rate (cone chart, peak, cone set)
    const double rate = c->step_peak ? 0.0 : rate_d;         // the peak segment's rate in the profile: 0 = a step (WP11)
    const int dhold = c->design_hold_min > 0 ? c->design_hold_min : c->hold_min;
    const double peak = c->peak_override_c > 0.0f ? (double)c->peak_override_c : design_peak(fire, rate_d, (double)dhold);
    r->peak_c = peak;
    witness_seg_t planned[3];
    plan_segs(peak, rate_d, dhold, planned);
    witness_cone_set_t cs;
    if (!witness_select_cone_set(planned, 3, 60.0f, &cs)) {
        r->no_set_cone = true;
        return;
    }
    r->guide_cone = cs.guide;
    r->fire_cone = cs.firing;
    r->guard_cone = cs.guard;
    const int role_cone[3] = {cs.guide, cs.firing, cs.guard};
    slots_t sl;
    slots_build(&sl, cs.guide, cs.guard, c->placed_off, c->e_scale);

    ffmodel_t ffm;
    {
        // the model the executor would have identified: the healthy plant (an aged element is not known)
        sim_kiln_state_t st1;
        sim_kiln_reset(&st1, &cfg);
        ffmodel_build(&cfg, &st1, peak, &ffm);
    }

    // controller
    pid_cfg_t pcfg = {.kp = 0.01f, .ki = 1.0e-5f, .kd = 2.0f, .d_filter_tau_s = 30.0f, .b = 1.0f, .pid_range_c = 100.0f};
    if (getenv("WP3_KP")) pcfg.kp = (float)atof(getenv("WP3_KP"));
    if (getenv("WP3_KI")) pcfg.ki = (float)atof(getenv("WP3_KI"));
    if (getenv("WP3_KD")) pcfg.kd = (float)atof(getenv("WP3_KD"));
    pid_state_t pst[NZ];
    for (int z = 0; z < NZ; z++) pid_reset(&pst[z]);

    // per-zone model estimators and truth
    heatwork_state_t hw[NZ];
    for (int z = 0; z < NZ; z++) heatwork_reset(&hw[z]);
    static double tf[NZ][3][MAXC];
    memset(tf, 0, sizeof tf);
    double tc_node[NZ];
    for (int z = 0; z < NZ; z++) tc_node[z] = cfg.zone[z].plant.ambient_c;
    static rings_t rg;
    memset(&rg, 0, sizeof rg);

    // schedule
    const double seg_target[3] = {600.0, peak - 100.0, peak};
    const double seg_rate[3] = {200.0, 100.0, rate};
    int seg = 0;
    double sp = 20.0;
    bool dwelling = false;
    double elapsed_s = 0.0;
    int dwell_min = c->hold_min;
    r->dwell_origin = c->origin_hold_min > 0 ? c->origin_hold_min : c->hold_min;
    double trim_prof[NZ] = {0}, trim_app[NZ] = {0};
    int trim_seg = 0xFF;
    const double slew = rate > 0.0 ? rate : 60.0;

    wrec_t w;
    memset(&w, 0, sizeof w);
    for (int i = 0; i < c->nsets; i++) w.placed[c->set_zone[i]] = true;
    for (int z = 0; z < NZ; z++) {
        w.lz0[z] = L->l[z];
        w.dt_use[z] = L->l[z];
        r->lz_before[z] = L->l[z];
    }
    w.headroom0 = WITNESS_FIRING_ADD_MAX_MIN - (c->hold_min > r->dwell_origin ? c->hold_min - r->dwell_origin : 0);
    if (w.headroom0 < 0) w.headroom0 = 0;
    bool fired[8] = {false}; // 0..5 the case's events; 6 the internal learned-offset-only look (decision 56, no observation); 7 the decision 69 follow-up look
    // Decision 69 (TC-fault option 1, executor parts; WP3_NO_TCEXEC=1 gives the base): (1) an odd zone (the BEHIND / UPRIGHT_LB latch) may also grow its trim while the
    // peak segment ramps, (2) it trims at WITNESS_TC_SLEW_MULT x the finish rate, (3) a look that flags a zone / direction no earlier look of the firing flagged asks for a
    // follow-up look of the same zones WITNESS_TC_FOLLOWUP_LOOK_MIN minutes later (production: witness_tc_sum_t.followup_min, the caller adds the clock time).
    const bool tcexec = !getenv("WP3_NO_TCEXEC");
    const char *te_off = getenv("WP3_TCEXEC_OFF"); // ablation: any of "ramp", "2x", "fu" (comma list) switches that part off
    const bool te_ramp = tcexec && !(te_off && strstr(te_off, "ramp"));
    const bool te_2x = tcexec && !(te_off && strstr(te_off, "2x"));
    const bool te_fc = te_ramp && te_2x && !(te_off && strstr(te_off, "fc")); // the forecast follows the odd zone's real trajectory (MED-2a)
    const bool te_fu = tcexec && !(te_off && strstr(te_off, "fu"));
    unsigned fu_mask_sim = 0; // production: witness_record fu_mask (zones that already asked), cleared on replaced_prev (LOW-3)
    ev_t fu_ev = {EV_RAMP, 0.0, 0u, 0, false};
    double fu_due_s = 0.0;
    fired[7] = true; // nothing pending
    obs_log_t pre_lg;        // scratch log of that internal apply (kept out of r->log so case indices stay on the user's looks)
    const ev_t pre_ev = {EV_RAMP, 0.0, 0u, 0, false};
    bool any_learned = false;
    for (int z = 0; z < NZ; z++)
        if (w.placed[z] && L->n[z] > 0) any_learned = true;
    bool repl_z[NZ];
    witness_tc_zone_in_t tcin[NZ];
    unsigned tc_beh[TC_NTH] = {0}, tc_ahd[TC_NTH] = {0};
    int tc_cmp = 0;
    bool restarted = false;
    unsigned noise = c->noise_seed ? c->noise_seed : 12345u;
    bool first_obs_done = false;
    double ilo[NZ][16], ihi[NZ][16]; // this firing's widened inference intervals per zone (look-again observations skipped), for the C6 learning target
    int nint[NZ] = {0};
    float reading[NZ];
    for (int z = 0; z < NZ; z++) reading[z] = 20.0f;
    const double max_s = 40.0 * 3600.0;
    double t = 0.0;
    bool done = false;
    long err_n = 0;
    double err_ss[NZ] = {0}, e_lo[NZ] = {0}, e_hi[NZ] = {0};
    double trim_mx[NZ] = {0}; // WP3_TRIMDUMP: highest applied trim per zone (decision 69: no zone but an odd one may end up with a higher own setpoint than the base)
    bool odd_ever[NZ] = {false};

    for (; t < max_s && !done; t += DT_S) {
        // ---- readings (what the executor sees) ----
        for (int z = 0; z < NZ; z++) reading[z] = sim_kiln_reading_c(&ps, &cfg, z) + c->tc_off[z];
        // ---- observations ----
        for (int e = 0; e <= 7; e++) {
            if (e < 6 && e >= c->nev) continue;
            if (fired[e]) continue;
            const bool pre = e == 6;
            const ev_t *ev = pre ? &pre_ev : (e == 7 ? &fu_ev : &c->ev[e]);
            bool trig = false;
            if (pre) trig = any_learned && !w.pre_done && !w.hot_start && !dwelling && seg == PEAK_SEG; // once the peak segment starts, before any look
            else if (e == 7) trig = t >= fu_due_s && seg == PEAK_SEG; // the follow-up: any time at the peak segment once due
            else if (ev->kind == EV_RAMP) { // the PRODUCTION trigger (witness_look_reached): the setpoint, or for a step peak the lagging zone's reading
                double zmin = NAN;
                for (int z = 0; z < NZ; z++)
                    if (!(reading[z] >= zmin)) zmin = reading[z];
                trig = !dwelling && seg == PEAK_SEG && witness_look_reached((int)ev->val, peak, rate, sp, zmin);
            }
            else trig = dwelling && dwell_min > 0 && elapsed_s >= ev->val * dwell_min * 60.0;
            if (!trig) continue;
            fired[e] = true;
            if (pre) w.pre_done = true;
            if (!pre && r->nlog >= 8) continue;
            obs_log_t *lg = pre ? &pre_lg : &r->log[r->nlog++];
            memset(lg, 0, sizeof *lg);
            lg->fired = true;
            lg->ev_idx = e;
            lg->refusal = "";
            lg->plan = -1;
            lg->dwell_old = dwell_min;
            lg->dwell_new = dwell_min;
            lg->dwelling = dwelling;
            for (int z = 0; z < NZ; z++) lg->true_state_firing[z] = -1;
            lg->r_need_zone = lg->r_cap_zone = -1;

            double zmean[NZ], zduty[NZ];
            for (int z = 0; z < NZ; z++) {
                zmean[z] = rg.count ? ring_mean(rg.rd[z], &rg, 150) : reading[z];
                zduty[z] = rg.count ? ring_mean(rg.du[z], &rg, 150) : 0.0;
            }
            const unsigned req = ev->mask;
            witness_state_t st[NZ][WITNESS_SET_CONES];
            witness_cone_fit_t fit[NZ][WITNESS_SET_CONES];
            witness_inference_t inf[NZ];
            for (int z = 0; z < NZ; z++) memset(&inf[z], 0, sizeof inf[z]);
            for (int z = 0; z < NZ; z++) {
                if (!(req & (1u << z)) || !w.placed[z]) continue;
                double fo[WITNESS_SET_CONES];
                for (int k = 0; k < WITNESS_SET_CONES; k++) {
                    const int phys = neigh(role_cone[k], c->placed_off);
                    const int sidx = phys >= 0 ? sl.slot_of[phys] : -1;
                    fo[k] = sidx >= 0 ? tf[z][c->obs_node][sidx] : 0.0;
                }
                for (int k = 0; k < WITNESS_SET_CONES; k++) {
                    st[z][k] = shifted_state(fo[k], c->thr_shift);
                    if (c->noise_p > 0.0f && (float)(lcg(&noise) % 10000) / 10000.0f < c->noise_p) {
                        const int dlt = (lcg(&noise) & 1u) ? 1 : -1;
                        int v = (int)st[z][k] + dlt;
                        st[z][k] = (witness_state_t)(v < 0 ? 0 : (v > 3 ? 3 : v));
                    }
                }
                if (ev->force_firing_down) {
                    st[z][1] = WITNESS_DOWN;
                    st[z][0] = WITNESS_DOWN;
                }
                if (ev->upright_mask & (1u << z))
                    for (int k = 0; k < WITNESS_SET_CONES; k++) st[z][k] = WITNESS_UPRIGHT;
                if (ev->misread_firing && (ev->misread_mask == 0u || (ev->misread_mask & (1u << z)))) {
                    int v = (int)st[z][1] + ev->misread_firing;
                    st[z][1] = (witness_state_t)(v < 0 ? 0 : (v > 3 ? 3 : v));
                }
                for (int k = 1; k < WITNESS_SET_CONES; k++)
                    if (st[z][k] > st[z][k - 1]) st[z][k] = st[z][k - 1];
                lg->true_state_firing[z] = (int)st[z][1];
                for (int k = 0; k < WITNESS_SET_CONES; k++) {
                    lg->states[z][k] = (int)st[z][k];
                    lg->f_seen[z][k] = fo[k];
                }
                for (int k = 0; k < WITNESS_SET_CONES; k++) {
                    fit[z][k].cone = role_cone[k];
                    fit[z][k].f = hw[z].f[role_cone[k]] + w.d_f[z][k];
                    fit[z][k].s = hw[z].s[role_cone[k]] + w.d_s[z][k];
                }
            }
            // ---- hot-start gate (anchoring) ----
            int placed_zone[NZ], np = 0;
            for (int z = 0; z < NZ; z++)
                if (w.placed[z]) placed_zone[np++] = z;
            bool in_req[NZ], anch[NZ], drv[NZ];
            bool any_pinned = false;
            for (int i = 0; i < np; i++)
                if (c->pinned_zone == placed_zone[i]) any_pinned = true;
            for (int i = 0; i < np; i++) {
                const int z = placed_zone[i];
                in_req[i] = (req & (1u << z)) != 0;
                anch[i] = w.anchored[z];
                drv[i] = in_req[i] || w.observed[z] || (any_pinned && c->pinned_zone == z);
            }
            const witness_apply_gate_t gate = witness_apply_gate(w.hot_start, np, in_req, anch, drv);
            if (gate.anchoring_only) {
                lg->anchoring_only = true;
                for (int z = 0; z < NZ; z++) {
                    if (!(req & (1u << z)) || !w.placed[z] || w.anchored[z]) continue;
                    witness_tx_result_t tx;
                    witness_cone_fit_t f0[WITNESS_SET_CONES];
                    for (int k = 0; k < WITNESS_SET_CONES; k++) {
                        f0[k].cone = role_cone[k];
                        f0[k].f = hw[z].f[role_cone[k]];
                        f0[k].s = hw[z].s[role_cone[k]];
                    }
                    witness_anchor_solve(f0, st[z], w.dt_use[z], zmean[z], &tx);
                    if (tx.status != WITNESS_TX_OK) {
                        lg->refusal = tx.status == WITNESS_TX_LOOK_AGAIN ? "look_again" : "anchor_refused";
                        continue;
                    }
                    w.tx[z] = tx.tx_min;
                    w.anchored[z] = true;
                    w.observed[z] = true;
                    for (int k = 0; k < WITNESS_SET_CONES; k++) {
                        double df = 0.0, ds = 0.0;
                        witness_anchor_add(role_cone[k], tx.tx_min, zmean[z], &df, &ds);
                        w.d_f[z][k] = df;
                        w.d_s[z][k] = ds;
                    }
                }
                // zones without an anchored set: guard cone gets the largest anchored t_x at their own mean
                double txmax = 0.0;
                bool any_anch = false;
                for (int z = 0; z < NZ; z++)
                    if (w.anchored[z]) {
                        any_anch = true;
                        if (w.tx[z] > txmax) txmax = w.tx[z];
                    }
                for (int z = 0; z < NZ && any_anch; z++) {
                    if (w.anchored[z]) continue;
                    double df = 0.0, ds = 0.0;
                    witness_anchor_add(cs.guard, txmax, zmean[z], &df, &ds);
                    w.d_f[z][2] = df;
                    w.d_s[z][2] = ds;
                }
                continue;
            }
            // ---- inference per requested set ----
            for (int z = 0; z < NZ; z++) {
                if (!(req & (1u << z)) || !w.placed[z]) continue;
                const double d0 = w.observed[z] ? w.dt_use[z] : L->l[z];
                // Decision 46: this firing's earlier non-look-again intervals intersect with the new one; the offset in use is the midpoint.
                witness_infer_firing(fit[z], st[z], ilo[z], ihi[z], nint[z], d0, w.lz0[z], &inf[z]);
            }
            for (int z = 0; z < NZ; z++) repl_z[z] = (req & (1u << z)) && w.placed[z] && inf[z].replaced_prev; // committed with the record below
            // ---- refusals ----
            witness_ref_set_t rs[NZ];
            for (int i = 0; i < np; i++) {
                const int z = placed_zone[i];
                rs[i].in_request = (req & (1u << z)) != 0;
                rs[i].pinned = c->pinned_zone == z;
                rs[i].observed_before = w.observed[z];
                rs[i].zone_ok = true;
                rs[i].zone_temp_c = (float)zmean[z];
                rs[i].inf = rs[i].in_request ? inf[z].status : WITNESS_INF_OK;
            }
            witness_ref_in_t ri = {.running = true, .seg_idx = seg, .witness_seg = PEAK_SEG, .peak_seg_now = PEAK_SEG,
                                   .peak_target_c = (float)peak, .sets = rs, .n_sets = np};
            const witness_refusal_t ref = witness_refusal_eval(&ri);
            if (ref != WITNESS_REF_NONE) {
                lg->refusal = witness_refusal_code(ref);
                continue;
            }
            // ---- zone inputs ----
            // ---- decision 68 (min2): this look's witness_tc output BEFORE the solve (the WP7 duty); WP3_NO_TCMIN2=1 gives the base. The learned
            // inputs stay 0 here; every latch, step and e2 decision needs !zones_differ ----
            witness_tc_out_t tcpre;
            memset(&tcpre, 0, sizeof tcpre);
            if (!pre && !getenv("WP3_NO_TCMIN2")) {
                witness_tc_zone_in_t tq[NZ];
                memset(tq, 0, sizeof tq);
                for (int z = 0; z < NZ; z++) {
                    if (!(req & (1u << z)) || !w.placed[z]) continue;
                    if (inf[z].look_again) {
                        if (isfinite(inf[z].dt_lo)) tq[z].kind = WITNESS_TC_UPRIGHT_LB, tq[z].dt = inf[z].dt_lo;
                    } else {
                        tq[z].kind = WITNESS_TC_BENT;
                        tq[z].dt = inf[z].dt_new;
                    }
                }
                witness_tc_suspect(tq, NZ, WITNESS_TC_SUSPECT_TH_C, &tcpre);
                if (tcpre.zones_differ) memset(&tcpre, 0, sizeof tcpre);
                for (int z = 0; z < NZ; z++) {
                    if (repl_z[z]) w.tc_odd[z] = false; // L4: a replacing look (decision 55) restarts the zone's flag
                    if (witness_tc_behind_mask(&tcpre) & (1u << z)) w.tc_odd[z] = true;
                }
            }
            witness_seg_t zseg[NZ][2];
            witness_fc_in_t fc[NZ];
            witness_zone_in_t zi[NZ];
            witness_trim_zone_t tz[NZ];
            const double rem_min = (double)dwell_min - (dwelling ? elapsed_s / 60.0 : 0.0);
            lg->rem_min = rem_min;
            for (int z = 0; z < NZ; z++) {
                zseg[z][0] = (witness_seg_t){(float)peak, (float)rate, (float)dwell_min};
                zseg[z][1] = (witness_seg_t){20.0f, 0.0f, 0.0f};
                memset(&fc[z], 0, sizeof fc[z]);
                fc[z].seg = zseg[z];
                fc[z].n = 2;
                fc[z].start_c = (float)zmean[z];
                fc[z].peak_idx = 0;
                fc[z].dwelling_peak = dwelling;
                fc[z].peak_hold_min = (float)(dwelling ? rem_min : dwell_min);
                fc[z].trim_now_c = (float)trim_app[z];
                fc[z].trim_final_c = (float)trim_prof[z];
                fc[z].trim_slew_c_hr = (float)slew;
                fc[z].odd_traj = te_fc && w.tc_odd[z];
                fc[z].fast_rate_c_hr = 60.0f;
                memset(&zi[z], 0, sizeof zi[z]);
                zi[z].zone = z;
                zi[z].has_set = w.placed[z];
                zi[z].observed = w.observed[z] || ((req & (1u << z)) != 0 && w.placed[z] && !inf[z].look_again); // decision 47: an all-Upright-only set is not observed
                zi[z].pinned = c->pinned_zone == z && w.placed[z];
                zi[z].relay_driving = true;
                // EA C3 stall emulation: dwelling in the peak while the reading sits well below the (trimmed) setpoint.
                {
                    const double slope = rg.count >= 150 ? (ring_mean(rg.rd[z], &rg, 75) - ring_mean(rg.rd[z], &rg, 150)) / 75.0 : 1.0; // C/s over the last ~5 min
                    zi[z].stalled = dwelling && elapsed_s >= 300.0 && slope < 0.01 && reading[z] < sp + trim_app[z] - 5.0;
                }
                zi[z].zone_ok = true;
                zi[z].f_fire = hw[z].f[cs.firing] + w.d_f[z][1];
                zi[z].s_fire = hw[z].s[cs.firing] + w.d_s[z][1];
                zi[z].f_guard = hw[z].f[cs.guard] + w.d_f[z][2];
                zi[z].s_guard = hw[z].s[cs.guard] + w.d_s[z][2];
                zi[z].dt_in_use = ((req & (1u << z)) && w.placed[z]) ? inf[z].dt_new : w.dt_use[z];
                // decision 52 (WP7 duty): copy witness_inference_t.dt_cap to the zone input while the intersection stands (a look-again keeps the earlier one)
                bool cap_has = w.has_cap[z];
                double cap_v = w.cap[z];
                if ((req & (1u << z)) && w.placed[z] && !inf[z].look_again) {
                    cap_has = true;
                    cap_v = inf[z].dt_cap;
                }
                zi[z].has_dt_cap = cap_has;
                zi[z].dt_cap = cap_v;
                // decision 56 (WP7 duty): the zone has at least one learned firing
                zi[z].has_learned = L->n[z] > 0;
                zi[z].l_z = L->l[z];
                zi[z].fc = &fc[z];
                bool lb_only = false;
                if (!pre && (req & (1u << z)) && w.placed[z] && inf[z].look_again && isfinite(inf[z].dt_lo) &&
                    witness_tc_lb_driver(&tcpre, z)) { // e2 (per look): the lower bound drives this solve; the true lag is larger
                    zi[z].observed = true;
                    zi[z].dt_in_use = inf[z].dt_lo;
                    zi[z].has_dt_cap = true;
                    zi[z].dt_cap = inf[z].dt_lo;
                    lb_only = true;
                }
                memset(&tz[z], 0, sizeof tz[z]);
                tz[z].eligible = true;
                tz[z].heating = true;
                tz[z].finish_short = false;
                tz[z].duty = (float)zduty[z];
                tz[z].ff_k_dc = c->model_identified && ffm.ok ? ffm.g[z][z] : 0.0f;
                tz[z].max_temp_c = c->ceiling_c[z] > 0.0f ? c->ceiling_c[z] : CEILING_DEFAULT_C;
                tz[z].target_c = (float)peak;
                tz[z].trim_now_c = (float)trim_prof[z];
                tz[z].trim_applied_c = (float)trim_app[z];
                tz[z].mean_c = (float)zmean[z];
                zi[z].lb_only = lb_only;
                tz[z].ahead = witness_tc_ahead(&tcpre, z);
                tz[z].odd = w.tc_odd[z];
                double lag_c = 0.0;
                if (witness_tc_step_lag(&tcpre, z, &lag_c)) tz[z].step_c = (float)witness_trim_flag_step_c(lag_c); // d: this look's lag, 10..25 C
            }
            static witness_trim_in_t ti;
            memset(&ti, 0, sizeof ti);
            ti.solve = (witness_solve_in_t){.zones = zi, .n_zones = NZ, .fire_cone = cs.firing, .guard_cone = cs.guard,
                                            .dwell_min_old = dwell_min, .seg_idx = seg, .witness_seg = PEAK_SEG,
                                            .dwelling = dwelling, .segment_elapsed_s = (float)(dwelling ? elapsed_s : 0.0),
                                            .headroom_min = w.headroom0 - w.added, .shorten_trim_first = false,
                                            .scheduled_dwell_min = r->dwell_origin, .has_scheduled_dwell = true, .learned_start = pre}; // decision 49: the scheduled hold; decision 62: true on the single learned-start solve only
            ti.trim_zone = tz;
            ti.cross_zone_max_delta_c = c->cross_zone_max_delta_c;
            for (int j = 0; j < NZ; j++)
                for (int zz = 0; zz < NZ; zz++)
                    ti.coupling[j][zz] = (c->model_identified && ffm.ok && j != zz) ? ffm.g[j][zz] : NAN;
            static witness_trim_out_t to;
            witness_trim_solve(&ti, &to);
            lg->r_need = to.hold.hold.r_need;
            lg->r_cap = to.hold.hold.r_cap;
            lg->r_need_zone = to.hold.hold.r_need_zone;
            lg->r_cap_zone = to.hold.hold.r_cap_zone;
            int kind = (int)to.recommended;
            if (c->force_plan) kind = c->force_plan_kind;
            const witness_plan_t *plan = kind == 0 ? &to.hold : (kind == 1 ? &to.trim : (kind == 2 ? &to.trim_hold : NULL));
            if (!to.ok || !plan || !plan->valid) kind = -1;
            lg->plan = kind;
            lg->hold_valid = to.hold.valid;
            lg->recommended = (int)to.recommended;
            lg->trim_possible = to.trim.valid || to.trim_hold.valid;
            // ---- gated D4 invariant (diagnosis sec 4): measured per apply, whatever plan is taken ----
            const double el_min_d4 = dwelling ? elapsed_s / 60.0 : 0.0;
            const int dwell_before = dwell_min;
            bool d4_event = false;
            int d4_ceil = 0;
            // Decision 49's "new cap" is the cap of the plan being applied (reading 57 extends the ceiling to Trim plans with their own r_need):
            // the TAKEN plan's r_cap, not the Hold plan's (coordinator reading 64; the harness used the Hold plan's and flagged a Trim+hold apply).
            const double d4_rcap = (kind >= 0 && plan) ? plan->hold.r_cap : to.hold.hold.r_cap;
            if (to.ok && dwell_min > r->dwell_origin && d4_rcap < (double)dwell_min - el_min_d4) {
                d4_ceil = (int)floor(el_min_d4 + d4_rcap + 1e-9);
                if (d4_ceil < r->dwell_origin) d4_ceil = r->dwell_origin;
                if (d4_ceil < (int)ceil(el_min_d4)) d4_ceil = (int)ceil(el_min_d4); // a hold cannot be shortened below the time already spent in it
                d4_event = d4_ceil <= dwell_min - 3;
            }
            // ---- apply ----
            if (kind >= 0 && plan) {
                const int nd = plan->hold.changed ? plan->hold.new_dwell_min : dwell_min;
                float nt[NZ], ot[NZ];
                const bool tchg = plan->trims_changed;
                bool nonzero = false;
                for (int z = 0; z < NZ; z++) {
                    ot[z] = (float)trim_prof[z];
                    nt[z] = tchg ? (float)plan->new_trim_c[z] : ot[z];
                    if (nt[z] != 0.0f) nonzero = true;
                }
                const int new_seg = tchg ? (nonzero ? PEAK_SEG : (trim_seg == 0xFF ? 0xFF : PEAK_SEG)) : trim_seg;
                if (nd != dwell_min || tchg) {
                    make_profile(&g_prof_a, seg_target, seg_rate, dwell_min);
                    make_profile(&g_prof_b, seg_target, seg_rate, nd);
                    const bool okd = witness_candidate_diff_trims_ok(&g_prof_a, &g_prof_b, PEAK_SEG,
                                                                     dwelling ? elapsed_s / 60.0 : 0.0, tz, ot, nt, NZ,
                                                                     trim_seg, new_seg, c->cross_zone_max_delta_c);
                    if (okd) {
                        if (nd > dwell_min) w.added += nd - dwell_min;
                        lg->changed = true;
                        lg->dwell_new = nd;
                        dwell_min = nd;
                        for (int z = 0; z < NZ; z++) trim_prof[z] = nt[z];
                        trim_seg = new_seg;
                    } else {
                        lg->diff_rejected = true;
                    }
                }
                lg->limited_by = (int)plan->hold.limited_by;
            }
            if (d4_event) {
                r->d4_events++;
                if (dwell_min > d4_ceil) {
                    r->d4_viol++;
                    if (r->d4_viol_log++ < 3 && getenv("WP3_D4LOG"))
                        printf("      D4 violation: dwell %d -> %d, ceiling %d (scheduled %d, r_cap %.1f, elapsed %.1f, plan %s)\n", dwell_before, dwell_min, d4_ceil,
                               r->dwell_origin, d4_rcap, el_min_d4, plan_name(lg->plan));
                }
            }
            if (pre) {
                r->pre_applies++;
                if (lg->changed) r->pre_changed++;
                if (dwell_min > dwell_before) r->pre_added_min += dwell_min - dwell_before;
                r->pre_rneed = lg->r_need;
                r->pre_rcap = lg->r_cap;
            }
            if (lg->changed && lg->limited_by == (int)WITNESS_LIM_ADD_MAX) r->nadd_max++;
            // decision 53: one correction adds at most WITNESS_ADD_MAX_MIN to the hold (a shortening keeps 60)
            if (dwell_min - dwell_before > WITNESS_ADD_MAX_MIN) report(false, "add30", "one correction added %d min (> %d)", dwell_min - dwell_before, WITNESS_ADD_MAX_MIN);
            // Decision 62: a look-again-only request (every requested zone answered "Look again") has no driver and must not correct anything,
            // however large the learned offsets are. Counted over every firing; the stale-learned grid (LRISK) gates it.
            if (!pre) {
                bool any_req = false, all_la = true;
                for (int z = 0; z < NZ; z++) {
                    if (!(req & (1u << z)) || !w.placed[z]) continue;
                    any_req = true;
                    if (!inf[z].look_again) all_la = false;
                }
                if (any_req && all_la) {
                    g_la_applies++;
                    if (lg->changed) g_la_changed++;
                }
            }
            // ---- record offsets and learn ----
            for (int z = 0; z < NZ; z++) {
                if (!(req & (1u << z)) || !w.placed[z]) continue;
                w.dt_use[z] = inf[z].dt_new;
                if (!inf[z].look_again) {
                    w.has_cap[z] = true;
                    w.cap[z] = inf[z].dt_cap;
                }
                if (repl_z[z]) { // decision 55 (WP7 duty): the replacing look restarts the zone's recorded intervals and its learning list
                    nint[z] = 0;
                    r->nrepl[z]++;
                    r->nobs_after_repl[z] = 0;
                }
                lg->dt[z] = inf[z].dt_new;
                lg->observed_zone[z] = !inf[z].look_again;
                if (!inf[z].look_again) w.observed[z] = true;
                double tgt = NAN; // look-again: no learning (learn_step changes nothing on NaN)
                if (!inf[z].look_again) {
                    r->nobs_after_repl[z]++;
                    if (nint[z] < 16) {
                        ilo[z][nint[z]] = inf[z].dt_lo;
                        ihi[z][nint[z]] = inf[z].dt_hi;
                        nint[z]++;
                    }
                    tgt = witness_learn_target_from_intervals(ilo[z], ihi[z], nint[z], w.lz0[z]);
                }
                witness_learn_in_t li = {.l_z0 = (float)w.lz0[z], .l_cur = (float)L->l[z], .d = (float)tgt,
                                         .ramp_time = !dwelling, .learn_big = c->learn_big_first,
                                         .first_update = !w.l_updated[z], .n_z = L->n[z]};
                witness_learn_out_t lo;
                witness_learn_step(&li, &lo);
                if (lo.changed) L->undo[z] = lo.undo_value;
                L->l[z] = lo.l_new;
                L->n[z] = lo.n_new;
                lg->l_after[z] = L->l[z];
                lg->l_target[z] = tgt;
                lg->look_again[z] = inf[z].look_again;
                if (!inf[z].look_again) w.l_updated[z] = true; // a look-again makes no update: n_z counts firings that learned (harness fix: it used to count at the first look of any kind)
            }
            // ---- witness_tc: zone far from its neighbours, every look; only sets observed at THIS look are marked (the WP7 duty) ----
            if (!pre) {
                memset(tcin, 0, sizeof tcin);
                for (int z = 0; z < NZ; z++) {
                    tcin[z].has_learned = L->n[z] > 0;
                    tcin[z].l_z = L->l[z];
                    tcin[z].n_z = L->n[z];
                    if (!(req & (1u << z)) || !w.placed[z]) continue;
                    if (inf[z].look_again) {
                        if (isfinite(inf[z].dt_lo)) tcin[z].kind = WITNESS_TC_UPRIGHT_LB, tcin[z].dt = inf[z].dt_lo;
                    } else {
                        tcin[z].kind = WITNESS_TC_BENT;
                        tcin[z].dt = inf[z].dt_new;
                    }
                }
                {
                    int nbent = 0;
                    for (int z = 0; z < NZ; z++) nbent += tcin[z].kind == WITNESS_TC_BENT;
                    if (nbent >= 3) tc_cmp++;
                }
                for (int k = 0; k < TC_NTH; k++) {
                    witness_tc_out_t to;
                    witness_tc_suspect(tcin, NZ, TC_TH[k], &to);
                    for (int z = 0; z < NZ; z++) {
                        if (to.reason[z] & (WITNESS_TC_REASON_BEHIND | WITNESS_TC_REASON_UPRIGHT_LB)) tc_beh[k] |= 1u << z;
                        if (to.reason[z] & WITNESS_TC_REASON_AHEAD) tc_ahd[k] |= 1u << z;
                    }
                }
            }
            if (!pre && te_fu) { // decision 69 (3): the record's commit_look sets followup_min for a zone / direction no earlier look flagged
                // not AHEAD: its follow-up only raised the neighbours of a low reader (measured); tcpre is empty for a zones_differ look (LOW-2)
                for (int z = 0; z < NZ; z++)
                    if (repl_z[z]) fu_mask_sim &= ~(1u << z);
                const unsigned bm = witness_tc_behind_mask(&tcpre);
                const bool fresh = (bm & ~fu_mask_sim) != 0u;
                fu_mask_sim |= bm;
                if (fresh) {
                    fu_ev.mask = req;
                    fu_due_s = t + 60.0 * WITNESS_TC_FOLLOWUP_LOOK_MIN;
                    fired[7] = false;
                    r->nfollow++;
                }
            }
            if (!pre) first_obs_done = true;
        }

        // ---- hot-start restart (W14): estimator and witness record restart, truth keeps its history ----
        if (c->restart_at_c > 0.0f && !restarted && sp >= c->restart_at_c) {
            restarted = true;
            for (int z = 0; z < NZ; z++) heatwork_reset(&hw[z]);
            w.hot_start = true;
            memset(w.anchored, 0, sizeof w.anchored);
            memset(w.observed, 0, sizeof w.observed);
            memset(w.d_f, 0, sizeof w.d_f);
            memset(w.d_s, 0, sizeof w.d_s);
            memset(nint, 0, sizeof nint);
            memset(w.has_cap, 0, sizeof w.has_cap);
            for (int z = 0; z < NZ; z++) w.dt_use[z] = L->l[z];
        }

        // ---- schedule stepper ----
        bool lock_ok = true, arrived = true;
        for (int z = 0; z < NZ; z++) {
            if (reading[z] < sp + fmin(0.0, trim_app[z]) - 25.0) lock_ok = false; // own setpoint (sp + applied trim; sec 4.8), min(shared, own) for arrival
            // production: a STEP peak is dwelling from its first tick but the ramp lock (25 C below the peak) holds the schedule until every driving zone is within 25 C; with stretch ON
            // the arrival gate then also holds the dwell timer until every zone is within the progress band (3 C default)
            const bool step_pk = seg == PEAK_SEG && seg_rate[seg] <= 0.0;
            const double arrive_band = step_pk ? (c->step_no_stretch ? 25.0 : 3.0) : 25.0;
            if (reading[z] < seg_target[seg] + fmin(0.0, trim_app[z]) - arrive_band) arrived = false;
        }
        if (!dwelling) {
            if (te_ramp && seg == PEAK_SEG && trim_seg == PEAK_SEG) // decision 69 (1): an odd zone's trim also slews while the peak segment ramps or waits to arrive (production in_trim_seg && !dwelling)
                for (int z = 0; z < NZ; z++) {
                    if (!w.tc_odd[z] || !(trim_prof[z] > 0.0)) continue; // LOW-1: growth in the ramp only towards a positive trim
                    const double step = (te_2x ? (double)witness_tc_odd_slew_c_hr((float)slew) : slew) * DT_S / 3600.0;
                    const double d = trim_prof[z] - trim_app[z];
                    trim_app[z] += d > step ? step : (d < -step ? -step : d);
                }
            if (sp < seg_target[seg]) {
                if (lock_ok || seg_rate[seg] <= 0.0) { // a step segment jumps to its target (no ramp to lock)
                    sp = seg_rate[seg] > 0.0 ? sp + seg_rate[seg] * DT_S / 3600.0 : seg_target[seg];
                    if (sp > seg_target[seg]) sp = seg_target[seg];
                }
            } else if (seg < PEAK_SEG) {
                seg++;
            } else if (arrived) {
                dwelling = true;
                elapsed_s = 0.0;
                for (int z = 0; z < NZ; z++) {
                    r->node_start[z][0] = sim_kiln_element_c(&ps, z);
                    r->node_start[z][1] = ps.zone[z].load_c;
                    r->node_start[z][2] = tc_node[z];
                    r->node_start[z][3] = ps.zone[z].sensor_node_c;
                    r->node_start[z][4] = reading[z];
                }
            }
        } else {
            elapsed_s += DT_S;
            for (int z = 0; z < NZ; z++) {
                const double step = (w.tc_odd[z] && te_2x ? (double)witness_tc_odd_slew_c_hr((float)slew) : slew) * DT_S / 3600.0;
                const double d = trim_prof[z] - trim_app[z];
                trim_app[z] += d > step ? step : (d < -step ? -step : d);
            }
        }
        if (dwelling && elapsed_s >= (double)dwell_min * 60.0) {
            done = true;
            break;
        }

        // ---- control ----
        float duty[NZ];
        if (dwelling) {
            err_n++;
            for (int z = 0; z < NZ; z++) {
                const double er = reading[z] - (sp + trim_app[z]);
                err_ss[z] += er * er;
                const double el = sim_kiln_element_c(&ps, z);
                if (err_n == 1 || el < e_lo[z]) e_lo[z] = el;
                if (err_n == 1 || el > e_hi[z]) e_hi[z] = el;
            }
        }
        for (int z = 0; z < NZ; z++) {
            if (trim_app[z] > trim_mx[z]) trim_mx[z] = trim_app[z];
            if (w.tc_odd[z]) odd_ever[z] = true;
            const float setp = (float)(sp + trim_app[z]);
            const float ffh = ff_duty(cent, z, (double)setp);
            float ffc = 0.0f; // climb feedforward: heat the thermal mass at the ramp rate
            if (!dwelling && sp < seg_target[seg]) {
                const sim_plant_cfg_t *pc = &cfg.zone[z].plant;
                const double cl = (double)pc->c_l_j_per_c * (pc->load_mass_mult > 0.0f ? pc->load_mass_mult : 1.0f) +
                                  (double)pc->c_l_fixed_j_per_c;
                ffc = (float)(((double)pc->c_e_j_per_c + cl) * (seg_rate[seg] / 3600.0) / (double)pc->heater_power_w);
            }
            float ffu = ffh + ffc;
            if (ffu > 1.0f) ffu = 1.0f;
            duty[z] = pid_update(&pst[z], &pcfg, setp, reading[z], DT_S, ffu, ffh);
            if (duty[z] < 0.0f) duty[z] = 0.0f;
            if (duty[z] > 1.0f) duty[z] = 1.0f;
        }
        for (int z = 0; z < NZ; z++) {
            rg.rd[z][rg.head] = reading[z];
            rg.du[z][rg.head] = duty[z];
        }
        rg.head = (rg.head + 1) % RING;
        if (rg.count < RING) rg.count++;

        if (getenv("WP3_TRACE") && ((long)(t / DT_S) % 150 == 0) && sp > peak - 130.0)
            printf("   t=%.0f sp=%.1f dwell=%d rd=%.1f E=%.1f L=%.1f S=%.1f duty=%.3f ff=%.3f\n", t, sp, dwelling, reading[1], sim_kiln_element_c(&ps, 1), ps.zone[1].load_c, ps.zone[1].sensor_node_c, duty[1], ff_duty(cent, 1, sp));
        sim_kiln_step(&ps, &cfg, duty, DT_S);

        // ---- truth and estimator ----
        const double div = dwelling && c->hold_div > 0.0f ? (double)c->hold_div : 1.0;
        for (int z = 0; z < NZ; z++) {
            const float rd = sim_kiln_reading_c(&ps, &cfg, z) + c->tc_off[z];
            heatwork_accumulate(&hw[z], rd, true, DT_S, true);
            if (rd > r->max_c) r->max_c = rd;
            const float ceil_z = c->ceiling_c[z] > 0.0f ? c->ceiling_c[z] : CEILING_DEFAULT_C;
            if (rd > ceil_z) r->over_ceiling = true;
            const double el = (double)sim_kiln_element_c(&ps, z), lo = (double)ps.zone[z].load_c;
            tc_node[z] += (0.5 * el + 0.5 * lo - tc_node[z]) / CONE_TAU_S * (double)DT_S;
            const double node_t[3] = {tc_node[z], lo, (double)ps.zone[z].sensor_node_c};
            for (int n = 0; n < 3; n++) {
                if (node_t[n] < HEATWORK_MIN_TEMP_C) continue;
                const double tk = node_t[n] + HEATWORK_C_TO_K;
                for (int s = 0; s < sl.nslots; s++)
                    tf[z][n][s] += exp(sl.lna[s] - sl.e[s] / (HEATWORK_R_J_MOL_K * tk)) * (double)DT_S / 3600.0 / div;
            }
        }
    }

    // ---- end of firing ----
    r->ran_ok = done && !ps.substep_capped;
    for (int z = 0; z < NZ; z++)
        if (ps.zone[z].delay_truncated) r->ran_ok = false;
    for (int z = 0; z < NZ; z++) {
        r->node_end[z][0] = sim_kiln_element_c(&ps, z);
        r->node_end[z][1] = ps.zone[z].load_c;
        r->node_end[z][2] = tc_node[z];
        r->node_end[z][3] = ps.zone[z].sensor_node_c;
        r->node_end[z][4] = reading[z];
    }
    for (int z = 0; z < NZ; z++) {
        r->err_rms[z] = err_n ? sqrt(err_ss[z] / (double)err_n) : 0.0;
        r->e_span[z] = e_hi[z] - e_lo[z];
    }
    r->dwell_final = dwell_min;
    for (int z = 0; z < NZ; z++) r->nint_end[z] = nint[z];
    if (getenv("WP3_TRIMDUMP")) { // developer dump (one line per firing, run order is deterministic): base vs new comparison of the own setpoints
        FILE *fd = fopen(getenv("WP3_TRIMDUMP"), "a");
        if (fd) {
            fprintf(fd, "%.2f %.2f %.2f %d%d%d %d %.0f %.0f %.0f %d\n", trim_mx[0], trim_mx[1], trim_mx[2], odd_ever[0], odd_ever[1], odd_ever[2], dwell_min,
                    (double)c->tc_off[0], (double)c->tc_off[1], (double)c->tc_off[2], r->nfollow);
            fclose(fd);
        }
    }
    if (done) tc_tally(c, w.placed, tc_beh, tc_ahd, tc_cmp);
    r->added_min = dwell_min - c->hold_min;
    r->t_end_s = t;
    r->hold_t_s = elapsed_s;
    for (int z = 0; z < NZ; z++) {
        r->trim_final[z] = trim_prof[z];
        const int sf = sl.slot_of[cs.firing], sg = sl.slot_of[cs.guard];
        for (int n = 0; n < 3; n++) {
            r->f_fire[z][n] = tf[z][n][sf];
            r->f_guard[z][n] = tf[z][n][sg];
        }
        r->f_est_fire[z] = hw[z].f[cs.firing] + w.d_f[z][1];
        r->dt_true_end[z] = witness_offset_for_f(hw[z].f[cs.firing] + w.d_f[z][1], hw[z].s[cs.firing] + w.d_s[z][1],
                                                 HEATWORK_KINETICS[cs.firing].e_j_mol, r->f_fire[z][c->obs_node < 3 ? c->obs_node : 0]);
        r->nb_rise[z] = ring_mean(rg.rd[z], &rg, 300) - peak - trim_app[z];
    }
}



// ----------------------------------------------------------------------------------------------------------
// Cases
// ----------------------------------------------------------------------------------------------------------
static int g_obs_node; // default observer node of base_cfg (0 cone node, 1 load node); main runs the single-run cases for both

static void base_cfg(fcfg_t *c)
{
    memset(c, 0, sizeof *c);
    c->load_mult = 1.0f;
    c->coupling_ratio = 0.5f;
    c->obs_node = g_obs_node;
    c->design_cone = cone_idx("6");
    c->finish_rate = 60.0f;
    c->hold_min = 10;
    c->pinned_zone = -1;
    c->hold_div = 1.0f;
    c->e_scale = 1.0f;
    c->nsets = 1;
    c->set_zone[0] = 1;
    c->ev[0] = (ev_t){EV_RAMP, 30.0, 0x2, 0, false};
    c->nev = 1;
}

static void all_sets(fcfg_t *c)
{
    c->nsets = 3;
    for (int z = 0; z < NZ; z++) c->set_zone[z] = z;
}

// Observation plan: 0 = last 30 min of the ramp, 1 = hold start, 2 = both.
// Late look (owner 2026-12-15, decision 67; WP11): a firing with NO origin hold at the peak gets one more look at the production lead
// (witness_late_look_lead_min) before the peak, observing the same zones as its last ramp look, as a CLEAN event of its own (it does NOT copy the
// ramp look's misread / upright flags: LOW-1). Called by obs_plan, before the mod / post hooks. WP3_NO_LATE_LOOK=1 gives the base.
static void late_look_append(fcfg_t *c)
{
    if (getenv("WP3_NO_LATE_LOOK")) return;
    const int lead = witness_late_look_lead_min(c->hold_min);
    if (lead <= 0 || c->nev == 0) return;
    int last_ramp = -1;
    for (int i = 0; i < c->nev; i++)
        if (c->ev[i].kind == EV_RAMP) {
            if (c->ev[i].val <= (double)lead) return; // a ramp look already within the lead of the peak: the late look would be redundant
            last_ramp = i;
        }
    if (last_ramp < 0) return; // a hold-only plan: no ramp look to pair with
    if (c->nev >= 6) {
        report(false, "latelook", "every hold-0 firing takes the late look (nev %d)", c->nev);
        return;
    }
    c->ev[c->nev++] = (ev_t){EV_RAMP, (double)lead, c->ev[last_ramp].mask, 0, false};
}

static void obs_plan(fcfg_t *c, int plan, unsigned mask)
{
    c->nev = 0;
    if (plan == 0 || plan == 2) c->ev[c->nev++] = (ev_t){EV_RAMP, 30.0, mask, 0, false};
    if (plan == 1 || plan == 2) c->ev[c->nev++] = (ev_t){EV_HOLD_FRAC, 0.0, mask, 0, false};
    late_look_append(c);
}

static void add_ev(fcfg_t *c, ev_kind_t k, double v, unsigned mask)
{
    c->ev[c->nev++] = (ev_t){k, v, mask, 0, false};
}

static void dump(const char *tag, const fcfg_t *c, const fres_t *r)
{
    printf("    %s: ran_ok=%d peak=%.1f t_end=%.0f dwell=%d (%+d) trims %.1f/%.1f/%.1f maxc=%.1f cones %s/%s/%s\n", tag,
           r->ran_ok, r->peak_c, r->t_end_s, r->dwell_final, r->added_min, r->trim_final[0], r->trim_final[1], r->trim_final[2],
           r->max_c, cone_table_get(r->guide_cone)->cone_label, cone_table_get(r->fire_cone)->cone_label,
           cone_table_get(r->guard_cone)->cone_label);
    for (int i = 0; i < r->nlog; i++) {
        const obs_log_t *l = &r->log[i];
        printf("      obs%d dwelling=%d ref='%s' anch=%d plan=%s(rec %s%s) chg=%d %d->%d rneed=%.1f(z%d) rcap=%.1f(z%d) lim=%d dt=%.1f/%.1f/%.1f diffrej=%d states z1 %d%d%d (F %.2f %.2f %.2f)\n",
               i, l->dwelling, l->refusal, l->anchoring_only, plan_name(l->plan), plan_name(l->recommended), l->fallback_bounded ? ", bounded-hold fallback" : "", l->changed,
               l->dwell_old, l->dwell_new, l->r_need, l->r_need_zone, l->r_cap, l->r_cap_zone, l->limited_by, l->dt[0], l->dt[1],
               l->dt[2], l->diff_rejected, l->states[1][0], l->states[1][1], l->states[1][2], l->f_seen[1][0], l->f_seen[1][1], l->f_seen[1][2]);
    }
    const double gl = guard_limit(r->fire_cone, r->guard_cone, c->finish_rate);
    for (int z = 0; z < NZ; z++)
        printf("      z%d fire C/L/S %.3f %.3f %.3f | guard %.3f %.3f %.3f (lim %.3f) est %.3f dtend %.1f nbrise %.1f\n", z,
               r->f_fire[z][0], r->f_fire[z][1], r->f_fire[z][2], r->f_guard[z][0], r->f_guard[z][1], r->f_guard[z][2], gl,
               r->f_est_fire[z], r->dt_true_end[z], r->nb_rise[z]);
}

static bool verbose(void) { return getenv("WP3_VERBOSE") != NULL; }

// ---- verdicts ----
#define NODES_CL 3u // cone node + load node
#define NODES_S 4u  // tip node (W1)

typedef struct {
    bool pass, ran;
    double fire_min;   // min over the fire-checked zones and nodes
    double guard_exc;  // max over the guard-checked zones and nodes of (F_guard - limit); <= 0 passes
    bool under, over;
    // INFORMATIONAL only (never gates): the same criterion scored on the observer's own truth node only.
    bool pass_obs;
    double fire_obs, guard_obs;
    // Primary verdict (reading 66): equivalent-cone offsets scored on the observer's node. cone_under: offset of the coldest fire-checked zone's firing F
    // (<= 0 means under-fired), cone_over: offset of the hottest zone's firing F, cone_miss: the cell's miss (hottest zone if > +CONE_BAND, else coldest
    // firing zone if < -CONE_BAND, else the larger magnitude). cone_ok: |cone_miss| <= CONE_BAND. Valid only when cone_valid (a cell with a fire mask).
    bool cone_valid, cone_ok;
    double cone_under, cone_over, cone_miss;
} cv_t;

// The cell miss from the two zone offsets (pure; the selection order is the owner's rule: over first, then under, then the larger magnitude).
static double cone_cell_miss(double over, double under)
{
    if (over > CONE_BAND) return over;
    if (under < -CONE_BAND) return under;
    return fabs(over) >= fabs(under) ? over : under;
}

static cv_t verdict(const fres_t *r, const fcfg_t *c, unsigned fmask, unsigned gmask, unsigned nodes)
{
    cv_t v;
    memset(&v, 0, sizeof v);
    v.ran = r->ran_ok && !r->no_set_cone;
    v.fire_min = 1e9;
    v.guard_exc = -1e9;
    if (!v.ran) return v;
    // Owner 2026-12-14: an observer run is scored on the node its observer read; the other node is information only.
    const unsigned nodes_all = nodes;
    if (nodes == NODES_CL) nodes = 1u << c->obs_node;
    const double gl = guard_limit(r->fire_cone, r->guard_cone, c->finish_rate);
    for (int z = 0; z < NZ; z++)
        for (int n = 0; n < 3; n++) {
            if (!(nodes & (1u << n))) continue;
            if ((fmask & (1u << z)) && r->f_fire[z][n] < v.fire_min) v.fire_min = r->f_fire[z][n];
            if ((gmask & (1u << z)) && r->f_guard[z][n] - gl > v.guard_exc) v.guard_exc = r->f_guard[z][n] - gl;
        }
    v.under = fmask && v.fire_min < 0.95;
    v.over = gmask && v.guard_exc > 0.0;
    v.pass = !v.under && !v.over && !r->over_ceiling;
    // informational (not gating): both nodes at once, the earlier strict reading (fire_obs/guard_obs/pass_obs now mean "both nodes")
    v.fire_obs = 1e9;
    v.guard_obs = -1e9;
    for (int z = 0; z < NZ; z++)
        for (int n = 0; n < 3; n++) {
            if (!(nodes_all & (1u << n))) continue;
            if ((fmask & (1u << z)) && r->f_fire[z][n] < v.fire_obs) v.fire_obs = r->f_fire[z][n];
            if ((gmask & (1u << z)) && r->f_guard[z][n] - gl > v.guard_obs) v.guard_obs = r->f_guard[z][n] - gl;
        }
    v.pass_obs = !(fmask && v.fire_obs < 0.95) && !(gmask && v.guard_obs > 0.0) && !r->over_ceiling;
    if (fmask) { // equivalent-cone verdict (primary): the hottest zone over fire-checked and guard-checked zones, the coldest over fire-checked zones
        double flo = 1e9, fhi = -1e9;
        for (int z = 0; z < NZ; z++)
            for (int n = 0; n < 3; n++) {
                if (!(nodes & (1u << n))) continue;
                const double fv = r->f_fire[z][n];
                if ((fmask & (1u << z)) && fv < flo) flo = fv;
                if (((fmask | gmask) & (1u << z)) && fv > fhi) fhi = fv;
            }
        v.cone_valid = true;
        v.cone_under = cone_offset(r->fire_cone, c->finish_rate, flo);
        v.cone_over = cone_offset(r->fire_cone, c->finish_rate, fhi);
        v.cone_miss = cone_cell_miss(v.cone_over, v.cone_under);
        v.cone_ok = fabs(v.cone_miss) <= CONE_BAND;
    }
    if (fmask) { // guard-only verdicts (fmask 0) are not cells of the firing-F distribution
        if (g_acc.n < 600) g_acc.fire[g_acc.n] = v.fire_min;
        g_acc.n++;
        g_acc.strict += v.pass;
        g_acc.obs += v.pass_obs;
        g_acc.over += v.over;
    }
    return v;
}

static unsigned set_mask(const fcfg_t *c)
{
    unsigned m = 0;
    for (int i = 0; i < c->nsets; i++) m |= 1u << c->set_zone[i];
    return m;
}

// ---- distribution of a cell grid ----
typedef struct {
    int n, pass, under, over, both, bad, pass_obs;
    double fire[512], gexc[512];
} dist_t;

static void dist_add(dist_t *d, const cv_t *v)
{
    if (d->n < 512) {
        d->fire[d->n] = v->ran ? v->fire_min : -1.0;
        d->gexc[d->n] = v->ran ? v->guard_exc : 9.0;
    }
    d->n++;
    if (!v->ran) { d->bad++; return; }
    if (v->pass) d->pass++;
    if (v->pass_obs) d->pass_obs++;
    if (v->under) d->under++;
    if (v->over) d->over++;
    if (v->under && v->over) d->both++;
}

static int cmpd(const void *a, const void *b)
{
    const double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static void dist_print(const char *id, dist_t *d)
{
    const int n = d->n < 512 ? d->n : 512;
    if (n == 0) return;
    qsort(d->fire, (size_t)n, sizeof(double), cmpd);
    qsort(d->gexc, (size_t)n, sizeof(double), cmpd);
    printf("  [%s] distribution over %d cells: pass %d (%.0f%%), under-fire %d, over-fire(guard) %d, both %d, bad-run %d\n", id, d->n,
           d->pass, 100.0 * d->pass / d->n, d->under, d->over, d->both, d->bad);
    printf("  [%s]   informational (not gating): criterion scored on the observer's own truth node only: %d/%d cells pass (%.0f%%)\n", id,
           d->pass_obs, d->n, 100.0 * d->pass_obs / d->n);
    printf("  [%s]   firing F min over cells:   min %.3f  p10 %.3f  median %.3f  p90 %.3f  max %.3f\n", id, d->fire[0], d->fire[n / 10],
           d->fire[n / 2], d->fire[(n * 9) / 10], d->fire[n - 1]);
    printf("  [%s]   guard excess over limit:  min %+.3f  p10 %+.3f  median %+.3f  p90 %+.3f  max %+.3f\n", id, d->gexc[0],
           d->gexc[n / 10], d->gexc[n / 2], d->gexc[(n * 9) / 10], d->gexc[n - 1]);
}

// A cell-grid case: `pass_frac_req` of the cells must pass the criterion.
static double dist_frac(const dist_t *d) { return d->n ? (double)d->pass / (double)d->n : 0.0; }

// Unit check of the equivalent-cone mapping against the table regenerated from the continuous integration (2026-12-15; the study's 2026-12-14 table used 0.25 C steps, about 0.01 cone off): the offset of F 0.95 and of the guard limit
// (the guard cone's F at the firing cone's chart point + 0.10, expressed as a firing-cone temperature) per cone and finish rate, plus the sign and the cell-miss
// selection order. The tolerance 0.002 cone covers the table's three printed digits.
// Independent reference (0.001 C midpoint steps, F interpolated inside the step): the temperature where `cone`'s 400 C ramp at `rate` reaches F = f.
static double ref_temp_for_f(int cone, double rate, double f)
{
    const double h = 0.001;
    double acc = 0.0, t = 400.0;
    while (t < 1700.0) {
        const double df = model_k_h(cone, t + 0.5 * h) * h / rate;
        if (acc + df >= f) return t + h * (f - acc) / df;
        acc += df;
        t += h;
    }
    return t;
}
static double ref_cone_offset(int fire, double rate, double f)
{
    const double t0 = ref_temp_for_f(fire, rate, 1.0), te = ref_temp_for_f(fire, rate, f);
    if (te >= t0) return (te - t0) / (ref_temp_for_f(witness_neighbour_cone(fire, +1), rate, 1.0) - t0);
    return (te - t0) / (t0 - ref_temp_for_f(witness_neighbour_cone(fire, -1), rate, 1.0));
}
static void case_cone_scale(void)
{
    printf("Cone scale: cone_offset() against the balance study's map table, sign and cell-miss selection\n");
    static const struct {
        const char *cone;
        double rate, f95, glim;
    } map[] = {{"04", 60.0, -0.023, 0.258}, {"04", 100.0, -0.022, 0.259}, {"04", 150.0, -0.021, 0.259},
               {"06", 60.0, -0.031, 0.411}, {"06", 100.0, -0.030, 0.388}, {"06", 150.0, -0.028, 0.370}};
    bool ok = true;
    double worst = 0.0;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
        const int fi = cone_idx(map[i].cone), g1 = neigh(fi, 1);
        const double o95 = cone_offset(fi, map[i].rate, 0.95);
        const double og = cone_offset_of_temp(fi, map[i].rate, temp_for_f(g1, map[i].rate, guard_limit(fi, g1, map[i].rate)));
        worst = fmax(worst, fmax(fabs(o95 - map[i].f95), fabs(og - map[i].glim)));
        if (fabs(o95 - map[i].f95) > 0.002 || fabs(og - map[i].glim) > 0.002) ok = false;
    }
    report(ok, "CONEMAP", "cone_offset matches the study's map (F 0.95 about -0.02 cone, guard limit about +0.26 cone for cone 04; worst difference %.4f)", worst);
    const int c6 = cone_idx("6");
    // The mapping is checked against the fine-step reference, not only against the study's table: the 0.25 C step integration read F 1 as -0.007 and the over side
    // 0.013 .. 0.026 cone low (review 2026-12-15). Rows: (cone, rate, F); the cone-6 F 1.25 at 60 C/h row is about +0.367.
    {
        static const struct {
            const char *cone;
            double rate, f;
        } rows[] = {{"6", 60.0, 1.0}, {"6", 60.0, 1.25}, {"6", 60.0, 0.7}, {"6", 100.0, 1.15}, {"04", 60.0, 1.0}, {"04", 150.0, 1.2}, {"04", 60.0, 0.95}};
        bool fine_ok = true;
        double fine_worst = 0.0;
        for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
            const int fi = cone_idx(rows[i].cone);
            const double d = fabs(cone_offset(fi, rows[i].rate, rows[i].f) - ref_cone_offset(fi, rows[i].rate, rows[i].f));
            fine_worst = fmax(fine_worst, d);
            if (!(d <= 0.001)) fine_ok = false;
        }
        report(fine_ok, "CONEMAP", "cone_offset equals the 0.001 C reference integration on %d rows (worst difference %.5f cone, limit 0.001)", (int)(sizeof rows / sizeof rows[0]), fine_worst);
        const double o125 = c6 >= 0 ? cone_offset(c6, 60.0, 1.25) : 9.0;
        report(fabs(o125 - 0.367) <= 0.002 && fabs(ref_cone_offset(c6, 60.0, 1.25) - 0.367) <= 0.002, "CONEMAP", "cone 6, F 1.25 at 60 C/h is %+.4f cone (reference %+.4f; expected +0.367)", o125, ref_cone_offset(c6, 60.0, 1.25));
        report(c6 >= 0 && fabs(cone_offset(c6, 60.0, 1.0)) < 0.001 && cone_offset(c6, 60.0, 1e-9) >= -9.0 && cone_offset(c6, 60.0, 1e-9) <= 9.0 && cone_offset(c6, 60.0, 1e9) == 9.0 &&
                   cone_offset(c6, 60.0, 0.0) == -9.0,
               "CONEMAP", "F 1 reads %+.5f cone (no step bias); a tiny positive F (1e-9) is clamped to %+.1f", c6 >= 0 ? cone_offset(c6, 60.0, 1.0) : 9.0, c6 >= 0 ? cone_offset(c6, 60.0, 1e-9) : 9.0);
    }
    if (getenv("WP3_ONLY") && strstr(getenv("WP3_ONLY"), "CONEMAP"))
        for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
            const int fi = cone_idx(map[i].cone), g1 = neigh(fi, 1);
            printf("MAPROW {\"%s\", %.1f, %.3f, %.3f}\n", map[i].cone, map[i].rate, cone_offset(fi, map[i].rate, 0.95),
                   cone_offset_of_temp(fi, map[i].rate, temp_for_f(g1, map[i].rate, guard_limit(fi, g1, map[i].rate))));
        }
    report(c6 >= 0 && fabs(cone_offset(c6, 60.0, 1.0)) < 0.02 && cone_offset(c6, 60.0, 1.3) > 0.0 && cone_offset(c6, 60.0, 0.7) < 0.0 && cone_offset(c6, 60.0, 1.3) > cone_offset(c6, 60.0, 1.1),
           "CONEMAP", "sign and order: F 1 is offset 0 (%+.4f), hotter F is positive and rising (%+.3f), cooler F is negative (%+.3f)", c6 >= 0 ? cone_offset(c6, 60.0, 1.0) : 9.0,
           c6 >= 0 ? cone_offset(c6, 60.0, 1.3) : 9.0, c6 >= 0 ? cone_offset(c6, 60.0, 0.7) : 9.0);
    report(cone_cell_miss(0.40, -0.50) == 0.40 && cone_cell_miss(0.20, -0.50) == -0.50 && cone_cell_miss(0.20, -0.30) == -0.30 && cone_cell_miss(0.30, -0.10) == 0.30 &&
               cone_cell_miss(-0.10, -0.30) == -0.30,
           "CONEMAP", "cell miss selection: hottest zone beyond +band first, then coldest beyond -band, else the larger magnitude");
    report(CONE_BAND == 0.35 && CONE_OVER_FAR == 0.50 && W15_MAX_OVER == 3, "CONEMAP", "the owner's rule is pinned: band +/-0.35 cone, residual at most 3 cells over, none beyond +0.50");
}

// ---- W1 ----
static void case_w1(void)
{
    printf("W1 matched: load 1x, cone 6, 60 C/hr, 10 min hold, truth on the TC tip node S\n");
    fcfg_t c;
    base_cfg(&c);
    c.obs_node = 2;
    obs_plan(&c, 2, 0x2);
    learned_t L;
    memset(&L, 0, sizeof L);
    static fres_t r;
    run_firing(&c, &L, &r);
    if (verbose()) dump("W1", &c, &r);
    bool none_changed = true;
    for (int i = 0; i < r.nlog; i++)
        if (r.log[i].changed) none_changed = false;
    const cv_t v = verdict(&r, &c, set_mask(&c), 0x7, NODES_S);
    report(v.ran, "W1", "plant ran");
    criterion("W1", none_changed && v.pass, "no change=%d dwell %d->%d, S node: fire F %.3f (>=0.95), guard excess %+.3f (<=0)", none_changed,
              c.hold_min, r.dwell_final, v.fire_min, v.guard_exc);
}

// ---- W2 / W3 ----
#define W3_MIN_F 0.85

// Single-run cone gates (reading 66, owner: within +/-0.35 cone of the target, gated on BOTH sides): the worst runs' coldest-zone offset (cone_under) may not fall
// below `floor_c`, the hottest-zone offset (cone_over) may not exceed `ceil_c`, and |cone_miss| <= CONE_BAND. floor_c = max(-CONE_BAND, measured - 0.02); ceil_c =
// min(+CONE_BAND, measured + 0.02) when the measured over offset is positive, +0.02 when it is not (the old guard-form over-fire bound, about +0.25 cone, is info only).
// Keyed by case id + observer node suffix; a case without an entry fails. A floor above -CONE_BAND is a recorded measured value, not a known gap.
typedef struct {
    const char *tag;
    double floor_c, ceil_c;
} floor_t;
static const floor_t FLOORS[] = {
    // measured (under / over, cone, 2026-12-15, sim_witness deterministic): W2 -0.300/-0.065, W3 -0.092/+0.159, W9 -0.136/-0.136 @C, -0.208/-0.208 @L, W11 -0.116/-0.097 @C, -0.318/-0.300 @L,
    // W13 -0.116/+0.092 @C, -0.318/-0.300 @L, W14 +0.026/+0.066 @C, -0.142/-0.102 @L
    {"W2", -0.320, 0.02},   {"W3", -0.112, 0.179},   {"W9@C", -0.156, 0.02},  {"W9@L", -0.228, 0.02},  {"W11@C", -0.136, 0.02}, {"W11@L", -0.338, 0.02}, {"W13@C", -0.136, 0.112},
    {"W13@L", -0.338, 0.02}, {"W14@C", 0.006, 0.086}, {"W14@L", -0.162, 0.02}, {NULL, 0.0, 0.0}};
// Worst values over the runs of one case: coldest zone offset, hottest zone offset, the cell miss of the largest magnitude.
typedef struct {
    double under, over, miss;
} cone_ext_t;
static cone_ext_t cone_ext_init(void)
{
    cone_ext_t x = {1e9, -1e9, 0.0};
    return x;
}
static void cone_ext_add(cone_ext_t *x, const cv_t *v)
{
    if (v->cone_under < x->under) x->under = v->cone_under;
    if (v->cone_over > x->over) x->over = v->cone_over;
    if (fabs(v->cone_miss) > fabs(x->miss)) x->miss = v->cone_miss;
}
static void gate_floor(const char *id, const cone_ext_t *x)
{
    char tag[40];
    snprintf(tag, sizeof tag, "%s%s", id, g_id_sfx);
    const floor_t *f = NULL;
    for (int i = 0; FLOORS[i].tag; i++)
        if (strcmp(FLOORS[i].tag, tag) == 0) f = &FLOORS[i];
    printf("  info [%s] cone: measured worst under offset %+.3f, worst over offset %+.3f, cone_miss %+.3f\n", tag, x->under, x->over, x->miss);
    report(f != NULL, tag, "cone under floor and over ceiling are recorded for this case");
    if (f) {
        char t2[48];
        snprintf(t2, sizeof t2, "%s:floor", tag);
        report(x->under >= f->floor_c, t2, "coldest zone %+.3f cone at or above the floor %+.3f (max(-%.2f, measured - 0.02))", x->under, f->floor_c, CONE_BAND);
        snprintf(t2, sizeof t2, "%s:ceil", tag);
        report(x->over <= f->ceil_c, t2, "hottest zone %+.3f cone at or below the ceiling %+.3f (min(+%.2f, measured + 0.02), +0.02 when measured <= 0)", x->over, f->ceil_c, CONE_BAND);
    }
    char t3[48];
    snprintf(t3, sizeof t3, "%s:miss", tag);
    report(fabs(x->miss) <= CONE_BAND, t3, "cone_miss %+.3f within +/-%.2f cone (over %+.3f, under %+.3f)", x->miss, CONE_BAND, x->over, x->under);
}

static void case_w2_w3(bool w3)
{
    g_tc_grp = w3 ? "W3" : "W2";
    const char *id = w3 ? "W3" : "W2";
    printf("%s %s: loads 1.5x and 3x, observed at hold start and in the last 30 min of the ramp\n", id,
           w3 ? "repeated (and again at 50% and 90% of the corrected hold)" : "cold centre");
    const float loads[2] = {1.5f, 3.0f};
    const int nodes_n = 2;
    bool all = true;
    char worst[200] = "";
    double worst_fire = 1e9, worst_g = -1e9, fmax_c = -1e9;
    cone_ext_t worst_cone = cone_ext_init();
    bool over_any = false;
    int w3_over = 0;
    double w3_fmin = 1e9;
    cone_ext_t w3_cmin = cone_ext_init();
    for (int ni = 0; ni < nodes_n; ni++)
        for (int li = 0; li < 2; li++)
            for (int pl = 0; pl < 2; pl++) {
                fcfg_t c;
                base_cfg(&c);
                c.load_mult = loads[li];
                c.obs_node = ni;
                obs_plan(&c, pl == 0 ? 2 : 1, 0x2); // gated cell: ramp-30 and hold start in one firing; second cell: hold start only (info)
                if (w3) {
                    add_ev(&c, EV_HOLD_FRAC, 0.5, 0x2);
                    add_ev(&c, EV_HOLD_FRAC, 0.9, 0x2);
                }
                learned_t L;
                memset(&L, 0, sizeof L);
                static fres_t r;
                run_firing(&c, &L, &r);
                char tag[80];
                snprintf(tag, sizeof tag, "%s load %.1f obs %s node %s", id, loads[li], pl == 0 ? "ramp-30+hold-start" : "hold-start-only(info)",
                         ni ? "L" : "C");
                if (verbose()) dump(tag, &c, &r);
                const cv_t v = verdict(&r, &c, set_mask(&c), 0x7, NODES_CL);
                bool caps_ok = r.added_min <= WITNESS_FIRING_ADD_MAX_MIN;
                for (int i = 0; i < r.nlog; i++) {
                    const int dd = r.log[i].dwell_new - r.log[i].dwell_old;
                    // decisions 53, 59: a correction adds at most 45 min; a shortening keeps 60
                    if (r.log[i].diff_rejected || dd > WITNESS_ADD_MAX_MIN || -dd > WITNESS_CORR_MAX_MIN) caps_ok = false;
                }
                report(caps_ok, id, "%s: caps (45 added per correction, 60 shortened, 120 per firing) hold", tag);
                printf("    %s: added %+d min (%d corrections), fire F min %.3f, guard excess %+.3f (observer node) => %s; [info: both nodes at once: fire %.3f guard %+.3f => %s]\n",
                       tag, r.added_min, r.nlog, v.fire_min, v.guard_exc,
                       v.pass ? "pass" : (v.under ? (v.over ? "UNDER+OVER" : "UNDER-fire") : "OVER-fire"), v.fire_obs, v.guard_obs,
                       v.pass_obs ? "pass" : "fail");
                if (w3) {
                    printf("    [W3] cell %s: firing F min %.3f guard excess %+.3f\n", tag, v.fire_min, v.guard_exc);
                    if (v.over) w3_over++;
                    if (v.fire_min < w3_fmin) w3_fmin = v.fire_min;
                    cone_ext_add(&w3_cmin, &v);
                }
                if (pl == 0 || !w3) { // W2 gates every cell, the hold-start-only (single look) cells included
                    if (v.over) over_any = true;
                    if (v.fire_min > fmax_c) fmax_c = v.fire_min;
                    if (v.fire_min < worst_fire) worst_fire = v.fire_min;
                    cone_ext_add(&worst_cone, &v);
                    if (v.guard_exc > worst_g) worst_g = v.guard_exc;
                }
                if (!v.pass && pl == 0) {
                    all = false;
                    snprintf(worst, sizeof worst, "%s", tag);
                }
            }
    if (!w3) {
        // Owner 2026-12-14 (decision 52): the cautious cap lets a firing observed once or twice end below F 1 (diagnosis 0.75-0.93);
        // the gate is "no over-fire", the firing-cone F range is reported. The original (every cell passes) stays as an info line.
        printf("  info [W2] original criterion (every cell passes both bounds): %s; gated cells' firing F range %.3f .. %.3f\n", all ? "pass" : "fail", worst_fire, fmax_c);
        gate_floor("W2", &worst_cone);
        criterion(id, !over_any, "no over-fire in any cell (max guard excess %+.3f); firing F range %.3f .. %.3f (under-fire accepted, decision 52)", worst_g,
                  worst_fire, fmax_c);
        return;
    }
    // Decision 61 (coordinator accepted the under-fire cost of the guard-forecast decay): W3 gates no over-fire and F >= 0.85 in all 8 cells; the
    // original criterion (every ramp-30 + hold-start cell meets both bounds) stays as an info line.
    printf("  info [W3] original criterion (every cell passes both bounds): %s (worst failing cell: %s; min fire F %.3f, max guard excess %+.3f)\n",
           all ? "pass" : "fail", worst[0] ? worst : "none", worst_fire, worst_g);
    printf("  info [W3] old under-fire rule: firing F >= %.2f in all 8 cells (min %.3f): %s\n", W3_MIN_F, w3_fmin, w3_fmin >= W3_MIN_F ? "met" : "not met");
    gate_floor("W3", &w3_cmin);
    criterion(id, w3_over == 0, "no over-fire in any of 8 cells (%d over); under side: coldest zone %+.3f cone (floor gated above; decision 61 restatement in cone terms)", w3_over, w3_cmin.under);
    g_tc_grp = "single";
}

// ---- W4 family ----
static void case_w4(void)
{
    printf("W4 one set: middle TC reads 20 C high, set at the middle\n");
    fcfg_t c;
    base_cfg(&c);
    c.tc_off[1] = 20.0f;
    obs_plan(&c, 1, 0x2);
    learned_t L;
    memset(&L, 0, sizeof L);
    static fres_t r;
    run_firing(&c, &L, &r);
    if (verbose()) dump("W4", &c, &r);
    const cv_t v = verdict(&r, &c, 0, 0x5, NODES_CL); // hot zones 0 and 2: guard part
    const bool capped = r.nlog > 0 && r.log[0].r_cap < r.log[0].r_need;
    printf("    middle (set) fire F C/L %.3f/%.3f, added %+d min, r_need %.1f r_cap %.1f (zone %d)\n", r.f_fire[1][0], r.f_fire[1][1],
           r.added_min, r.nlog ? r.log[0].r_need : -1.0, r.nlog ? r.log[0].r_cap : -1.0, r.nlog ? r.log[0].r_cap_zone : -1);
    // Invariant independent of the MISS listing: a lengthening never goes past the guard cap (dwell <= origin + floor(r_cap) of the first plan).
    report(r.nlog >= 1 && r.dwell_final <= (r.log[0].dwell_old > (int)floor(r.log[0].r_cap + 1e-9) ? r.log[0].dwell_old : (int)floor(r.log[0].r_cap + 1e-9)),
           "W4", "dwell %d within the guard cap (r_cap %.1f, origin dwell %d)", r.dwell_final, r.nlog ? r.log[0].r_cap : -1.0, r.nlog ? r.log[0].dwell_old : 0);
    // Owner 2026-12-14 (54): zones without cones assume the median lag of the observed sets, sets per zone stay optional; the guard of the
    // coneless hot zones ending over the limit when one set's thermocouple reads 20 C high is the accepted risk: reported, not gated.
    report_only("W4", "hot zones (no set) guard excess %+.3f (limit <= 0; accepted), guard cap binds for them (r_cap<r_need: %d), middle set fire F C/L %.3f/%.3f", v.guard_exc, capped,
                r.f_fire[1][0], r.f_fire[1][1]);
}

static void case_w4b_d(int variant) // 0 = b multi-set, 1 = d pinned
{
    const char *id = variant ? "W4d" : "W4b";
    printf("%s %s: middle TC reads 20 C high, a set at each zone\n", id, variant ? "pinned (top set pinned)" : "multi-set, all observed");
    fcfg_t c;
    base_cfg(&c);
    c.tc_off[1] = 20.0f;
    all_sets(&c);
    if (variant) c.pinned_zone = 2;
    obs_plan(&c, variant ? 1 : 1, 0x7);
    learned_t L;
    memset(&L, 0, sizeof L);
    static fres_t r;
    run_firing(&c, &L, &r);
    if (verbose()) dump(id, &c, &r);
    const cv_t vg = verdict(&r, &c, 0, 0x7, NODES_CL);
    const bool conflict = r.nlog > 0 && r.log[0].r_cap < r.log[0].r_need;
    bool fire_ok_all = true;
    for (int z = 0; z < NZ; z++)
        if (r.f_fire[z][c.obs_node] < 0.95) fire_ok_all = false;
    printf("    firing F (C/L): z0 %.3f/%.3f z1 %.3f/%.3f z2 %.3f/%.3f, guard excess %+.3f, added %+d, conflict named (r_cap<r_need): %d, driving zone %d\n",
           r.f_fire[0][0], r.f_fire[0][1], r.f_fire[1][0], r.f_fire[1][1], r.f_fire[2][0], r.f_fire[2][1], vg.guard_exc, r.added_min,
           conflict, r.nlog ? r.log[0].r_need_zone : -1);
    if (!variant) {
        criterion(id, vg.ran && !vg.over && (fire_ok_all || conflict), "every set meets the guard part (excess %+.3f); firing F>=0.95 everywhere (%d) or conflict named (%d)", vg.guard_exc, fire_ok_all, conflict);
    } else {
        const bool follows_top = r.nlog > 0 && r.log[0].r_need_zone == 2;
        const bool mid_short = r.f_fire[1][c.obs_node] < 0.95;
        criterion(id, vg.ran && !vg.over && follows_top && mid_short, "hold follows the top set (driving zone %d), guard part holds (excess %+.3f), middle set ends short (F C/L %.3f/%.3f)",
                  r.nlog ? r.log[0].r_need_zone : -1, vg.guard_exc, r.f_fire[1][0], r.f_fire[1][1]);
    }
}

static void case_w4c(void)
{
    printf("W4c multi-set shorten: every TC reads 10 C low (zones 10 C hot), 30 min hold, one set unobserved then observed\n");
    fcfg_t c;
    base_cfg(&c);
    c.hold_min = 30;
    for (int z = 0; z < NZ; z++) c.tc_off[z] = -10.0f;
    all_sets(&c);
    c.nev = 0;
    add_ev(&c, EV_HOLD_FRAC, 0.0, 0x3); // zones 0 and 1 observed, zone 2 left out
    add_ev(&c, EV_HOLD_FRAC, 0.25, 0x4); // then zone 2
    learned_t L;
    memset(&L, 0, sizeof L);
    static fres_t r;
    run_firing(&c, &L, &r);
    if (verbose()) dump("W4c", &c, &r);
    const bool no_cut_first = r.nlog >= 1 && r.log[0].dwell_new >= r.log[0].dwell_old;
    const cv_t v = verdict(&r, &c, 0x7, 0x7, NODES_CL);
    printf("    first obs (one set unobserved): %d->%d; final dwell %d; fire F min %.3f guard excess %+.3f\n", r.nlog ? r.log[0].dwell_old : 0,
           r.nlog ? r.log[0].dwell_new : 0, r.dwell_final, v.fire_min, v.guard_exc);
    criterion("W4c", no_cut_first && v.pass, "no shortening before every set is observed (%d); criterion at every set (pass %d: fire min %.3f, guard %+.3f)",
              no_cut_first, v.pass, v.fire_min, v.guard_exc);
}

// ---- W5 aged kiln ----
static void case_w5(void)
{
    printf("W5 aged kiln: middle element weakened so the middle zone stalls 15 C short\n");
    fcfg_t c;
    base_cfg(&c);
    const double peak = design_peak(c.design_cone, c.finish_rate, c.hold_min);
    c.weak[1] = weak_for_shortfall(get_cfg(c.load_mult, c.coupling_ratio), peak, 15.0); // steady-state calibration
    obs_plan(&c, 2, 0x2);
    add_ev(&c, EV_HOLD_FRAC, 0.5, 0x2);
    add_ev(&c, EV_HOLD_FRAC, 0.9, 0x2);
    learned_t L;
    memset(&L, 0, sizeof L);
    static fres_t r;
    run_firing(&c, &L, &r);
    if (verbose()) dump("W5", &c, &r);
    const cv_t v = verdict(&r, &c, 0x2, 0x7, NODES_CL);
    const cv_t vg = verdict(&r, &c, 0, 0x7, NODES_CL);
    bool conflict = false;
    for (int i = 0; i < r.nlog; i++)
        if (r.log[i].r_cap < r.log[i].r_need) conflict = true;
    printf("    weak fraction %.3f (closed-loop calibrated to a 15 C end stall without observations); middle reading at end %.1f vs peak %.1f; added %+d\n", c.weak[1], r.node_end[1][4], r.peak_c, r.added_min);
    // Reclassed D/EA (coordinator, WP3 fix round): the guard excess of the healthy zones is executor ramp-lock pacing with an aged zone (the
    // ramp waits for the weak zone, so the healthy zones sit at the peak for longer), not the witness; the weak-zone release rule is a separate
    // future package (plan "Weak-zone release"). The witness is gated on what it controls: no minutes past the guard cap (D4 invariant) and
    // the firing cap, and the conflict named. The guard excess and the original criterion stay as info lines.
    printf("  info [W5] original criterion (fire F >= 0.95 and guard part): %s (fire F min %.3f, guard excess %+.3f; cause: executor ramp-lock pacing with an aged zone, D/EA)\n",
           v.pass ? "pass" : "fail", v.fire_min, v.guard_exc);
    criterion("W5", vg.ran && r.d4_viol == 0 && r.added_min <= WITNESS_FIRING_ADD_MAX_MIN && conflict,
              "stalled middle: no witness minutes past the cap (D4 violations %d, added %+d min <= %d), conflict named (%d); guard excess %+.3f and firing F %.3f are info (ramp-lock pacing, stall %.1f C short)",
              r.d4_viol, r.added_min, WITNESS_FIRING_ADD_MAX_MIN, conflict, vg.guard_exc, v.fire_min, r.peak_c - r.node_end[1][4]);
}

// ---- W6 / W6b ----
static void case_w6(void)
{
    printf("W6 wrong cones placed 4 numbers hotter than shown; W6b placed 2 numbers hotter\n");
    for (int pass = 0; pass < 2; pass++) {
        fcfg_t c;
        base_cfg(&c);
        c.placed_off = pass == 0 ? 4 : 2;
        obs_plan(&c, 2, 0x2);
        learned_t L;
        memset(&L, 0, sizeof L);
        static fres_t r;
        run_firing(&c, &L, &r);
        if (verbose()) dump(pass == 0 ? "W6" : "W6b", &c, &r);
        if (pass == 0) {
            bool refused = r.nlog > 0, unchanged = r.dwell_final == c.hold_min;
            for (int i = 0; i < r.nlog; i++)
                if (!(strcmp(r.log[i].refusal, "implausible") == 0 || strcmp(r.log[i].refusal, "contradiction") == 0 ||
                      strcmp(r.log[i].refusal, "order") == 0))
                    refused = false;
            // Owner/coordinator reading (wp3diag2): all-Upright gives look_again (no change), not a refusal; gate = no change, refusal info.
            printf("  info [W6] original criterion (refused at every observation): %s\n", refused ? "pass" : "fail");
            criterion("W6", unchanged, "no change at any observation (refusal or look again: '%s'), dwell %d->%d", r.nlog ? r.log[0].refusal : "none", c.hold_min,
                      r.dwell_final);
        } else {
            bool caps_ok = r.added_min <= WITNESS_FIRING_ADD_MAX_MIN;
            for (int i = 0; i < r.nlog; i++)
                if (abs(r.log[i].dwell_new - r.log[i].dwell_old) > WITNESS_CORR_MAX_MIN) caps_ok = false;
            const double gl = guard_limit(r.fire_cone, r.guard_cone, c.finish_rate);
            printf("    W6b: first obs: ref='%s' plan=%s %d->%d; final dwell %+d min; true guard F C/L %.3f/%.3f (limit %.3f); firing F C/L %.3f/%.3f\n",
                   r.nlog ? r.log[0].refusal : "", r.nlog ? plan_name(r.log[0].plan) : "none", r.nlog ? r.log[0].dwell_old : 0,
                   r.nlog ? r.log[0].dwell_new : 0, r.added_min, r.f_guard[1][0], r.f_guard[1][1], gl, r.f_fire[1][0], r.f_fire[1][1]);
            criterion("W6b", caps_ok && r.ran_ok, "recorded: extension %+d min within the 60/120 min caps (%d)", r.added_min, caps_ok);
        }
    }
}

// ---- grid helpers ----
typedef struct {
    float load, rate;
    int hold, plan; // plan: 0 ramp, 1 hold
} cell_t;

static int build_grid(cell_t *g, int max, bool small)
{
    const float loads_f[4] = {1.0f, 1.5f, 2.0f, 3.0f};
    const float loads_s[2] = {1.0f, 3.0f};
    const float rates[3] = {30.0f, 60.0f, 150.0f};
    const int holds[3] = {0, 10, 30};
    int n = 0;
    const int nl = small ? 2 : 4;
    for (int li = 0; li < nl; li++)
        for (int ri = 0; ri < 3; ri++)
            for (int hi = 0; hi < 3; hi++)
                for (int pl = 0; pl < 2; pl++) {
                    if (holds[hi] == 0 && pl == 1) continue; // no hold to observe in
                    if (n >= max) return n;
                    g[n++] = (cell_t){small ? loads_s[li] : loads_f[li], rates[ri], holds[hi], pl};
                }
    return n;
}

static void cell_cfg(fcfg_t *c, const cell_t *cl)
{
    base_cfg(c);
    c->load_mult = cl->load;
    c->finish_rate = cl->rate;
    c->hold_min = cl->hold;
    obs_plan(c, cl->plan == 0 ? 0 : 1, 0x2);
}

// W7 / W10 / W15 / T8 share this runner. `mod` lets the caller change each cell's config.
typedef void (*mod_fn)(fcfg_t *c, const cell_t *cl, int variant);

typedef void (*post_fn)(fcfg_t *c, int variant);
static post_fn g_post = NULL; // called on every grid cell after the grid added its re-observations
static bool g_reobs = true; // owner 2026-12-14: grid cells re-observe at 50% and 90% of the hold
static int g_stride = 1; // info-only variant: every g_stride-th cell

typedef enum {
    GATE_NO_OVER,  // W7: the accepted cone-over residual (same limits as GATE_W15; kept as its own mode for the plan's naming)
    GATE_W15,      // W15: residual from model error accepted (owner 2026-12-14, 54-56 answers): at most W15_MAX_OVER cells more than CONE_BAND cone over, none beyond CONE_OVER_FAR
    GATE_REPORT    // W10: accepted misread risk, numbers only
} grid_gate_t;

// W15 residual (E -20 % truth: the true offset lies outside the widened interval), restated in cone terms (reading 66): at most W15_MAX_OVER cells more than
// CONE_BAND cone over the target and none beyond CONE_OVER_FAR. Measured values are in the plan (sec 9.3, reading 66); the old guard-excess form (3 cells,
// +0.05, reading 65) stays an info line.
// Cone-gate regression bounds per grid tag (reading 66, measured 2026-12-14 on the WP2k production, decay 0.40): `under`: cells more than CONE_BAND cone under
// the target (measured + 1); `over`: cells more than CONE_BAND cone over (the measured count, no slack); `depth`: the sum over those cells of the under-miss in cones (measured + 5 %). A bound that moves needs a decision, not an
// edit. A grid without an entry fails. The old firing-F columns (under-fire count, shortfall, p10) are printed as info only.
typedef struct {
    const char *tag;
    int under, over;
    double depth;
} bound_t;
// WP11 (2026-12-16): the W7 / W15 under bounds are tightened to what the late look (decision 67) buys: measured under cells + 1 and depth + 5 % with the
// late look taken (W7 11 -> 5, W15@C 9 -> 8, W15+@C 6 -> 5, W15@L 28 -> 18, W15+@L 24 -> 13). Without it (late lead 0) W7 measures 10 under.
static const bound_t BOUNDS[] = {
    {"W7", 5, 0, 3.465},
    {"W7+", 5, 2, 3.465},
    {"W15@C", 8, 0, 3.957},
    {"W15+@C", 5, 0, 2.791},
    {"T8@C", 142, 0, 108.348},
    {"T8+@C", 135, 0, 103.213},
    {"W15@L", 18, 0, 16.304},
    {"W15+@L", 13, 0, 14.292},
    {"T8@L", 167, 0, 150.658},
    {"T8+@L", 160, 4, 136.972},
    {"LRISK@C no looks", 4, 0, 1.586},
    {"LRISK@C looks", 1, 0, 0.050},
    {"LRISK@L no looks", 6, 0, 3.053},
    {"LRISK@L looks", 2, 0, 0.383},
    {NULL, 0, 0, 0.0}};
static const bound_t *bound_for(const char *tag)
{
    for (int i = 0; BOUNDS[i].tag; i++)
        if (strcmp(BOUNDS[i].tag, tag) == 0) return &BOUNDS[i];
    return NULL;
}

// Per-grid equivalent-cone statistics (reading 66): cells within the band, over / under it, the mean |miss|, the extremes, the under depth.
typedef struct {
    int n, pass, over, under, over_far, both;
    double sum_abs, max_over, max_under, depth;
} cone_acc_t;
static void cone_acc_add(cone_acc_t *a, const cv_t *v)
{
    if (!v->ran || !v->cone_valid) return;
    a->n++;
    a->sum_abs += fabs(v->cone_miss);
    if (v->cone_ok) a->pass++;
    else if (v->cone_miss > 0.0) {
        a->over++;
        if (v->cone_miss > CONE_OVER_FAR) a->over_far++;
    } else {
        a->under++;
        a->depth += -v->cone_miss;
    }
    if (v->cone_over > CONE_BAND && v->cone_under < -CONE_BAND) a->both++; // one zone over and another under in the same cell
    if (v->cone_miss > a->max_over) a->max_over = v->cone_miss;
    if (v->cone_miss < a->max_under) a->max_under = v->cone_miss;
}
// The side-by-side table printed at the end of the run (cone node and load node of the same grid next to each other).
typedef struct {
    char tag[48];
    cone_acc_t a;
} cone_row_t;
static cone_row_t g_rows[64];
static int g_nrows;
static void cone_print(const char *tag, const cone_acc_t *a)
{
    printf("  info [%s] CONE pass/over/under %d/%d/%d of %d; mean |miss| %.3f cone, max over %+.3f, max under %+.3f, under depth %.3f cone, cells beyond +%.2f: %d, both over and under %d\n", tag, a->pass, a->over,
           a->under, a->n, a->n ? a->sum_abs / a->n : 0.0, a->max_over, a->max_under, a->depth, CONE_OVER_FAR, a->over_far, a->both);
    if (g_nrows < 64) {
        snprintf(g_rows[g_nrows].tag, sizeof g_rows[g_nrows].tag, "%s", tag);
        g_rows[g_nrows++].a = *a;
    }
}
static void cone_table_print(void)
{
    printf("CONE TABLE (reading 66; band +/-%.2f cone; pass/over/under, mean |miss|, max over, max under, under depth)\n", CONE_BAND);
    for (int i = 0; i < g_nrows; i++) {
        const cone_acc_t *a = &g_rows[i].a;
        printf("  %-20s %3d/%3d/%3d of %3d  mean %.3f  over %+.3f  under %+.3f  depth %7.3f\n", g_rows[i].tag, a->pass, a->over, a->under, a->n, a->n ? a->sum_abs / a->n : 0.0, a->max_over,
               a->max_under, a->depth);
    }
}
// Under side of the cone gate: the count of cells more than CONE_BAND cone under (measured + 1) and the depth (measured + 5 %).
static void gate_cone_under(const char *tag, const cone_acc_t *a)
{
    const bound_t *b = bound_for(tag);
    cone_print(tag, a);
    report(b != NULL, tag, "a cone regression bound is recorded for this grid");
    if (!b) return;
    char t2[64];
    const int ceil_over = strcmp(tag, "T8+@L") == 0 ? W15_MAX_OVER + 1 : W15_MAX_OVER; // T8+@L is the one recorded exception (reading 66)
    snprintf(t2, sizeof t2, "%s:over", tag);
    report(a->over <= b->over && a->over <= ceil_over && a->over_far == 0, t2, "cone-over cells %d within the regression bound %d (measured, no slack; absolute ceiling %d, none beyond +%.2f: %d)", a->over, b->over,
           ceil_over, CONE_OVER_FAR, a->over_far);
    snprintf(t2, sizeof t2, "%s:under", tag);
    report(a->under <= b->under, t2, "cone-under cells %d within the regression bound %d (measured + 1; under-fire is a failure, it may not grow)", a->under, b->under);
    snprintf(t2, sizeof t2, "%s:depth", tag);
    report(a->depth <= b->depth, t2, "depth of the cone-under: sum of the under-miss %.3f cone (bound %.3f)", a->depth, b->depth);
}

static bool g_twin_info; // twin runs report the witness's share instead of gating it (T8L: open trim/cap finding, plan 7.2)
static bool g_twin; // T8H: also run each cell without the re-observations (the gate on the witness's share)
static int g_d4_events_total; // summed over the D4-gated grids (non-vacuity gate in main)

// Under-fire cause classes (printed per grid; owner 2026-12-14: "underfiring is nearly as bad as overfiring"). Classified from the firing's own
// record; with WP3_ORACLE_CLASSES set a truth oracle (the same cell with no looks and a fixed hold, bisected up to origin + 180 min) adds
// "infeasible by hold": no hold reaches F >= 0.95 inside the guard limit. The oracle costs ~8 extra firings per under-fire cell, so it is off by default.
enum { UC_LIMIT, UC_CAP, UC_NOCORR, UC_OTHER, UC_INFEAS, UC_N };
static const char *const UC_NAME[UC_N] = {"add/firing limit", "guard/cautious cap (r_cap < r_need)", "no correction made", "other (misread/model/timing)", "infeasible by hold (oracle)"};

static int under_class(const fres_t *r)
{
    bool lim = false, cap = r->pre_rcap + 0.5 < r->pre_rneed && r->pre_applies > 0, chg = r->added_min > 0 || r->pre_changed > 0;
    for (int i = 0; i < r->nlog; i++) {
        const int lb = r->log[i].limited_by;
        if (r->log[i].changed) chg = true;
        if (r->log[i].changed && (lb == (int)WITNESS_LIM_ADD_MAX || lb == (int)WITNESS_LIM_FIRING_120 || lb == (int)WITNESS_LIM_CORR_60 ||
                                  lb == (int)WITNESS_LIM_DWELL_MAX || lb == (int)WITNESS_LIM_HALF || lb == (int)WITNESS_LIM_ELAPSED))
            lim = true;
        if (lb == (int)WITNESS_LIM_GUARD_CAP || r->log[i].r_cap + 0.5 < r->log[i].r_need) cap = true;
    }
    return lim ? UC_LIMIT : (cap ? UC_CAP : (!chg ? UC_NOCORR : UC_OTHER));
}

static bool oracle_infeasible(const fcfg_t *c, const fres_t *r, int hold, unsigned fm)
{
    int lo = 0, hi = hold + 180, best = -1;
    double gbest = 9.0;
    while (lo <= hi) {
        const int m = (lo + hi) / 2;
        fcfg_t co = *c;
        co.nev = 0;
        co.design_hold_min = hold;
        co.peak_override_c = (float)r->peak_c;
        co.hold_min = m;
        co.origin_hold_min = hold;
        learned_t Lo;
        memset(&Lo, 0, sizeof Lo);
        static fres_t ro;
        run_firing(&co, &Lo, &ro);
        const cv_t vo = verdict(&ro, &co, fm, 0x7, NODES_CL);
        if (vo.fire_min >= 0.95) { best = m; gbest = vo.guard_exc; hi = m - 1; } else lo = m + 1;
    }
    return !(best >= 0 && gbest <= 0.0);
}

static void print_under_classes(const char *id, const int *cls)
{
    printf("  info [%s] under-fire cause classes:", id);
    for (int k = 0; k < UC_N; k++)
        if (k != UC_INFEAS || getenv("WP3_ORACLE_CLASSES")) printf(" %s %d;", UC_NAME[k], cls[k]);
    printf("\n");
}

// `dense`: extra looks at 25 % and 70 % of the hold besides the 50 % and 90 % ones (the "denser-look" variant gated beside every grid).
// `under_max`: regression bound on the under-fire cell count (measured + 1; owner: under-fire is nearly as bad as over-fire, it may not grow silently).
static void run_grid(const char *id, mod_fn mod, int nvar, bool small, grid_gate_t gate, bool all_sets_flag, unsigned fire_mask_override, bool dense, int expect_cells)
{
    static cell_t g[80];
    const int n = build_grid(g, 80, small);
    static dist_t d;
    memset(&d, 0, sizeof d);
    cone_acc_t ca;
    memset(&ca, 0, sizeof ca);
    char tagb[48];
    snprintf(tagb, sizeof tagb, "%s%s", id, g_id_sfx);
    g_tc_grp = id;
    const char *tag = tagb; // the grid's id with its observer node suffix, for the check lines that do not go through criterion()
    int d4_ev = 0, d4_viol = 0, twin_bad = 0, twin_n = 0, twin_raw = 0;
    double twin_worst = -1e9, shortfall = 0.0;
    int cls[UC_N] = {0};
    // The grid must be the one the plan names (W7 FULL loads {1, 1.5, 2, 3}x = 120 cells; W15 120; T8 240; W10 60): a shrunk grid gates nothing.
    report(n * nvar == expect_cells || g_stride > 1, tag, "grid size %d cells == %d (the plan's grid)", n * nvar, expect_cells);
    double fmin_firing = 1e9, fmax_firing = -1e9;
    for (int v = 0; v < nvar; v++)
        for (int i = 0; i < n; i += g_stride) {
            fcfg_t c;
            cell_cfg(&c, &g[i]);
            if (all_sets_flag) all_sets(&c), obs_plan(&c, g[i].plan == 0 ? 0 : 1, 0x7);
            if (mod) mod(&c, &g[i], v);
            if (g_reobs) {
                const unsigned lm = all_sets_flag ? 0x7 : 0x2;
                if (dense) add_ev(&c, EV_HOLD_FRAC, 0.25, lm);
                add_ev(&c, EV_HOLD_FRAC, 0.5, lm);
                if (dense) add_ev(&c, EV_HOLD_FRAC, 0.7, lm);
                add_ev(&c, EV_HOLD_FRAC, 0.9, lm);
            }
            if (g_post) g_post(&c, v);
            learned_t L;
            memset(&L, 0, sizeof L);
            static fres_t r;
            run_firing(&c, &L, &r);
            const unsigned fm = fire_mask_override ? fire_mask_override : set_mask(&c);
            const cv_t cv = verdict(&r, &c, fm, 0x7, NODES_CL);
            dist_add(&d, &cv);
            cone_acc_add(&ca, &cv);
            if (cv.ran) {
                if (cv.fire_min < fmin_firing) fmin_firing = cv.fire_min;
                if (cv.fire_min > fmax_firing) fmax_firing = cv.fire_min;
            }
            if (cv.ran && cv.under) {
                shortfall += 0.95 - cv.fire_min;
                int k = under_class(&r);
                if (getenv("WP3_ORACLE_CLASSES") && oracle_infeasible(&c, &r, g[i].hold, fm)) k = UC_INFEAS;
                cls[k]++;
            }
            d4_ev += r.d4_events;
            d4_viol += r.d4_viol;
            if (r.added_min >= 60) printf("    [%s] added-minutes cell: v%d load %.1f rate %.0f hold %d plan %d added %d\n", tag, v, g[i].load, g[i].rate, g[i].hold, g[i].plan, r.added_min);
            if (r.d4_events > 0) printf("    [%s] D4 event cell: v%d load %.1f rate %.0f hold %d plan %d (events %d)\n", tag, v, g[i].load, g[i].rate, g[i].hold, g[i].plan, r.d4_events);
            if (g_twin && cv.ran) { // the no-look twin: the same cell without the re-observations; the witness's share of the guard excess must not exceed it
                fcfg_t c2;
                cell_cfg(&c2, &g[i]);
                if (all_sets_flag) all_sets(&c2), obs_plan(&c2, g[i].plan == 0 ? 0 : 1, 0x7);
                if (mod) mod(&c2, &g[i], v);
                learned_t L2;
                memset(&L2, 0, sizeof L2);
                static fres_t r2;
                g_tc_skip = true;
                run_firing(&c2, &L2, &r2);
                g_tc_skip = false;
                const cv_t cv2 = verdict(&r2, &c2, fm, 0x7, NODES_CL);
                if (cv2.ran) {
                    twin_n++;
                    if (cv.guard_exc - cv2.guard_exc > twin_worst) twin_worst = cv.guard_exc - cv2.guard_exc;
                    if (cv.guard_exc > cv2.guard_exc + 0.005) twin_raw++;
                    // gated on the over-fire side only: a look that spends margin while still below the guard (excess < 0) harms nothing
                    if (fmax(cv.guard_exc, 0.0) > fmax(cv2.guard_exc, 0.0) + 0.005) {
                        twin_bad++;
                        if (g_twin_info) printf("    [%s] twin cell: v%d load %.1f rate %.0f hold %d obs %s: guard excess %+.3f with looks, %+.3f without\n", tag, v, g[i].load, g[i].rate, g[i].hold, g[i].plan ? "hold" : "ramp", cv.guard_exc, cv2.guard_exc);
                    }
                }
            }
            if (verbose() || (!cv.pass && getenv("WP3_FAILS")))
                printf("    %s v%d load %.1f rate %.0f hold %d obs %s: fire %.3f guard %+.3f %s%s\n", id, v, g[i].load, g[i].rate, g[i].hold,
                       g[i].plan ? "hold" : "ramp", cv.fire_min, cv.guard_exc, cv.pass ? "pass" : "FAIL", cv.over ? " (over-fire)" : "");
            if (verbose() || (!cv.cone_ok && getenv("WP3_FAILS")))
                printf("    %s v%d load %.1f rate %.0f hold %d obs %s: cone miss %+.3f (over %+.3f under %+.3f) %s\n", id, v, g[i].load, g[i].rate, g[i].hold, g[i].plan ? "hold" : "ramp",
                       cv.cone_miss, cv.cone_over, cv.cone_under, cv.cone_ok ? "pass" : "FAIL");
        }
    g_mid_mult = 0.0f;
    g_tc_grp = "single";
    dist_print(id, &d);
    double max_exc = -1e9;
    for (int k = 0; k < (d.n < 512 ? d.n : 512); k++)
        if (d.gexc[k] > max_exc && d.gexc[k] < 8.0) max_exc = d.gexc[k];
    printf("  info [%s] over-fire cells %d, max guard excess %+.3f; D4 withdrawal events %d, ceiling violations %d\n", id, d.over, max_exc, d4_ev, d4_viol);
    printf("  info [%s] pass/over/under %d/%d/%d of %d; firing F min %.3f median %.3f max %.3f\n", id, d.pass, d.over, d.under, d.n, fmin_firing,
           d.n ? d.fire[d.n / 2 < 512 ? d.n / 2 : 511] : 0.0, fmax_firing);
    print_under_classes(id, cls);
    g_d4_events_total += d4_ev;
    // Gated D4 invariant (diagnosis sec 4, decision 49 + reading 57): an apply that has witness-added minutes, r_cap < r_now and a ceiling
    // at least 3 min below the dwell never leaves the dwell above max(scheduled, floor(elapsed + r_cap)), whatever plan was taken.
    report(d4_viol == 0, tag, "D4 ceiling honoured at every apply (%d events, %d violations)", d4_ev, d4_viol);
    // A run that did not finish (ran_ok false: substep cap, delay truncation, peak not reached) is no cell of the distribution: none may hide.
    report(d.bad == 0, tag, "every run finished (%d unfinished of %d)", d.bad, d.n);
    if (g_twin) {
        printf("  info [%s] with-looks guard excess minus the no-look twin: worst %+.4f over %d cells, %d above +0.005 (%d counting margin spent below the guard)\n", tag, twin_worst, twin_n, twin_bad, twin_raw);
        if (g_twin_info) printf("  info [%s] REPORT ONLY (open finding for the trim / cap owner, plan 7.2): %d cells where the looks leave the guard excess above the no-look twin by more than 0.005\n", tag, twin_bad);
        else report(twin_bad == 0, tag, "the witness's share of the guard excess: with looks no worse than the no-look twin in every cell (%d cells worse, worst %+.4f)", twin_bad, twin_worst);
    }
    printf("  info [%s] depth (old firing-F columns, info only): under-fire cells %d, shortfall sum %.3f F, p10 firing F %.3f\n", tag, d.under, shortfall, d.n ? d.fire[d.n / 10 < 512 ? d.n / 10 : 511] : 0.0);
    if (gate != GATE_REPORT) gate_cone_under(tag, &ca);
    else cone_print(tag, &ca);
    if (gate == GATE_NO_OVER || gate == GATE_W15) {
        // the accepted residual (reading 66) applies to every gated grid; T8+@L is the one recorded exception (4 cells, max +0.367, reading 66)
        const bound_t *bb = bound_for(tag);
        const int over_lim = bb ? bb->over : 0; // the per-grid measured bound (gate_cone_under); W15_MAX_OVER (+1 for T8+@L) stays the absolute ceiling there
        criterion(id, ca.over <= over_lim && ca.over_far == 0,
                  "cone-over only the accepted residual (%d of %d cells more than +%.2f cone over, limit %d; %d beyond +%.2f, limit 0; max over %+.3f); cone pass %d (%.1f%%), under %d [info: old guard rule over %d, max guard excess %+.3f; old pass %d]",
                  ca.over, ca.n, CONE_BAND, over_lim, ca.over_far, CONE_OVER_FAR, ca.max_over, ca.pass, ca.n ? 100.0 * ca.pass / ca.n : 0.0, ca.under, d.over, max_exc, d.pass);
    } else {
        memset(&g_acc, 0, sizeof g_acc);
        printf("  info [%s] REPORT ONLY (%s): cone over %d of %d cells, max over %+.3f; cone under %d, pass %d [old rule: over-fire %d, max guard excess %+.3f; under-fire %d, pass %d]\n", id,
               strcmp(id, "T8H") == 0 ? "executor over-fire, class of W5; not gated" : "accepted misread risk, owner 2026-12-14", ca.over, ca.n, ca.max_over, ca.under, ca.pass, d.over, max_exc,
               d.under, d.pass);
    }
}

static void mod_t8h(fcfg_t *c, const cell_t *cl, int v)
{ // T8H: the middle zone carries 2x / 3x / 4x the load (a decaying extra lag, no TC offset), weak / strong coupling
    (void)cl;
    const float mm[3] = {2.0f, 3.0f, 4.0f};
    c->mid_mult = mm[v % 3];
    c->coupling_ratio = (v / 3) == 0 ? 0.1f : 1.5f;
}

static void mod_none(fcfg_t *c, const cell_t *cl, int v) { (void)c; (void)cl; (void)v; }

static void mod_node(fcfg_t *c, const cell_t *cl, int v) { (void)cl; c->obs_node = v; }

static void mod_shift(fcfg_t *c, const cell_t *cl, int v)
{
    (void)cl;
    c->thr_shift = v == 0 ? 0.15f : -0.15f;
}

static void mod_pert(fcfg_t *c, const cell_t *cl, int v)
{
    (void)cl;
    switch (v) {
    case 0: c->hold_div = 2.0f; break;
    case 1: c->hold_div = 3.0f; break;
    case 2: c->e_scale = 0.8f; break;
    default: c->e_scale = 1.2f; break;
    }
}

static const float T8_COLD[4] = {0.0f, 10.0f, 20.0f, 30.0f};
static void mod_t8l(fcfg_t *c, const cell_t *cl, int v) // T8L: the middle TC reads {0, 10, 20, 30} C LOW (zone hot, cones ahead)
{
    (void)cl;
    c->tc_off[1] = -T8_COLD[v % 4];
    c->coupling_ratio = (v / 4) == 0 ? 0.1f : 1.5f;
}
// FF (decision 69 MED-2b): a HEALTHY kiln (no TC offset) with one false flag injected on the middle zone's first look: v0 / v1 its firing cone misread one / two
// states behind (a wrong BEHIND), v2 its three cones all read Upright (a wrong UPRIGHT_LB), v3 a slow cone: the middle TC 5 C high, so its cones really lag 5 C.
static void ff_inject(fcfg_t *c, int idx, int v)
{
    if (v == 0 || v == 1) c->ev[idx].misread_firing = -(v + 1), c->ev[idx].misread_mask = 0x2;
    else if (v == 2) c->ev[idx].upright_mask = 0x2;
    else c->tc_off[1] = 5.0f;
}
static void mod_ff(fcfg_t *c, const cell_t *cl, int v)
{
    (void)cl;
    c->coupling_ratio = 0.1f;
    if (c->nev >= 1) ff_inject(c, 0, v);
}
// FFL: the same false flags on the firing's LAST look (nothing after it can correct it), injected after the grid added its re-observations.
static void mod_ffl(fcfg_t *c, const cell_t *cl, int v)
{
    (void)cl;
    c->coupling_ratio = 0.1f;
}
static void post_ffl(fcfg_t *c, int v)
{
    // the firing's LAST look that can fire: a hold-0 firing has no hold re-observations (they never trigger), so its last look is the late look
    int idx = c->nev - 1;
    while (idx > 0 && c->hold_min == 0 && c->ev[idx].kind != EV_RAMP) idx--;
    if (c->nev >= 1) ff_inject(c, idx, v);
}
static void mod_step(fcfg_t *c, const cell_t *cl, int v) // STEP (WP11): the peak segment is a step (ramp rate 0); the looks trigger on the lagging zone's reading
{
    (void)cl;
    (void)v;
    c->step_peak = true;
}
static void mod_stepn(fcfg_t *c, const cell_t *cl, int v) // STEPN (WP11): the step peak with stretch off: no arrival wait, so a hold-0 firing has no look window
{
    mod_step(c, cl, v);
    c->step_no_stretch = true;
}
static void mod_t8(fcfg_t *c, const cell_t *cl, int v)
{
    (void)cl;
    c->tc_off[1] = T8_COLD[v % 4];
    c->coupling_ratio = (v / 4) == 0 ? 0.1f : 1.5f;
}

// ---- W8 / W9 ----
static void case_w8(void)
{
    printf("W8 cones ahead: TC reads 15 C low (zones 15 C hot), 30 min hold\n");
    fcfg_t c;
    base_cfg(&c);
    c.hold_min = 30;
    // The load node lags the TC by ~19 C: on the load-node run the offset must exceed that lag for the cones to be ahead (wp3diag2 H4).
    for (int z = 0; z < NZ; z++) c.tc_off[z] = g_obs_node == 1 ? -35.0f : -15.0f;
    obs_plan(&c, 2, 0x2);
    add_ev(&c, EV_HOLD_FRAC, 0.4, 0x2);
    learned_t L;
    memset(&L, 0, sizeof L);
    static fres_t r;
    run_firing(&c, &L, &r);
    if (verbose()) dump("W8", &c, &r);
    int corr = 0;
    for (int i = 0; i < r.nlog; i++)
        if (r.log[i].changed) corr++;
    const cv_t v = verdict(&r, &c, set_mask(&c), 0x7, NODES_CL);
    const double elapsed_min = r.hold_t_s / 60.0;
    criterion("W8", r.dwell_final < c.hold_min && corr <= 2 && v.fire_min >= 0.95 && (double)r.dwell_final >= ceil(elapsed_min) - 1e-9,
              "hold %d->%d in %d correction(s) (<=2), cooling segment still runs (dwell >= elapsed), fire F min %.3f guard excess %+.3f", c.hold_min,
              r.dwell_final, corr, v.fire_min, v.guard_exc);
}

static void case_w9(void)
{
    printf("W9 misread: firing cone reported Down while the true state is lower\n");
    fcfg_t c;
    base_cfg(&c);
    c.hold_min = 30;
    c.nev = 0;
    add_ev(&c, EV_HOLD_FRAC, 0.3, 0x2);
    c.ev[0].force_firing_down = true;
    add_ev(&c, EV_HOLD_FRAC, 0.6, 0x2); // a following true observation, which contradicts the misread: the latest look wins (decision 55)
    learned_t L;
    memset(&L, 0, sizeof L);
    static fres_t r;
    run_firing(&c, &L, &r);
    if (verbose()) dump("W9", &c, &r);
    const cv_t v = verdict(&r, &c, set_mask(&c), 0x7, NODES_CL);
    bool half_ok = true;
    if (r.nlog >= 1) {
        const int rem = r.log[0].dwell_old - (int)(0.3 * r.log[0].dwell_old);
        half_ok = r.log[0].dwell_old - r.log[0].dwell_new <= (rem + 1) / 2 + 1;
        printf("    misread correction: %d->%d (remaining hold about %d min); true firing state seen by the observer %d; then %d->%d\n",
               r.log[0].dwell_old, r.log[0].dwell_new, rem, r.log[0].true_state_firing[1], r.nlog > 1 ? r.log[1].dwell_old : 0,
               r.nlog > 1 ? r.log[1].dwell_new : 0);
    }
    // Decision 55 (owner 2026-12-14): the contradicting true look replaces the misread one (no refusal), the zone's recorded intervals and the
    // learning list restart from it (WP7 duty), so the later true look intersects only with true looks. The misread was cut at most half and
    // the follow-up lengthens again within the guard; the firing F is below the old bar because the cautious cap (52) and the 30 min rule (53)
    // lengthen only part of the way (reported). The original criterion stays as an info line.
    const bool replaced = r.nrepl[1] >= 1;
    const bool restarted_ok = replaced && r.nint_end[1] == r.nobs_after_repl[1];
    const bool relengthens = r.nlog > 1 && r.log[1].dwell_new > r.log[1].dwell_old && !r.log[1].diff_rejected;
    printf("  info [W9] original criterion (misread cut at most half, true follow-up restores F >= 0.95 and the guard): %s\n", half_ok && v.pass ? "pass" : "fail");
    {
        cone_ext_t x9 = cone_ext_init();
        cone_ext_add(&x9, &v);
        gate_floor("W9", &x9);
    }
    criterion("W9", half_ok && !v.over && replaced && restarted_ok && relengthens,
              "one misread cuts at most half the remaining hold (%d), the contradicting look replaces it (%d replacements), recorded intervals restarted (%d of %d kept), the follow-up lengthens again (%d), guard holds (%+.3f); fire F min %.3f",
              half_ok, r.nrepl[1], r.nint_end[1], r.nobs_after_repl[1], relengthens, v.guard_exc, v.fire_min);
    {
        // Info only: a second true look at 90% of the hold refines the replacing look (50% / 90% looks fix a one-look under-fire, decision 52).
        fcfg_t c2 = c;
        add_ev(&c2, EV_HOLD_FRAC, 0.9, 0x2);
        learned_t L2;
        memset(&L2, 0, sizeof L2);
        static fres_t r2;
        run_firing(&c2, &L2, &r2);
        const cv_t v2 = verdict(&r2, &c2, set_mask(&c2), 0x7, NODES_CL);
        memset(&g_acc, 0, sizeof g_acc);
        printf("  info [W9%s] with a second true look at 90%%: fire F min %.3f, guard excess %+.3f, dwell %d, recorded intervals %d of %d since the replacing look => %s\n", g_id_sfx,
               v2.fire_min, v2.guard_exc, r2.dwell_final, r2.nint_end[1], r2.nobs_after_repl[1], v2.pass ? "pass" : "fail");
    }
}

// ---- W11..W13: learning ----
typedef struct {
    double l[24];
    int added[24];
    int changed_n[24];
    double crit_fire[24], crit_gexc[24], crit_cone[24], crit_over[24], crit_miss[24];
    bool crit[24];
    bool safe[24];     // no guard cone over its limit (decision 52: under-fire is accepted, over-fire is not)
    double pre_rneed[24], pre_rcap[24];
    int pre_added[24]; // minutes the learned-offset-only apply added before the first look (decision 56)
    int look_added[24];
} traj_t;

static double true_offset_ref(const fcfg_t *base)
{
    fcfg_t c = *base;
    c.nev = 0;
    learned_t L;
    memset(&L, 0, sizeof L);
    static fres_t r;
    run_firing(&c, &L, &r);
    return r.dt_true_end[1];
}

static int g_mis_dir = -2; // W12: the misread, in states added to the firing-cone state of the firing's last look
static void run_learning(const fcfg_t *base, int nf, traj_t *t, int mis_firing, bool learn_big_first_firing)
{
    learned_t L;
    memset(&L, 0, sizeof L);
    for (int k = 0; k < nf; k++) {
        fcfg_t c = *base;
        c.noise_seed = base->noise_seed ? base->noise_seed + 7919u * (unsigned)k : 0;
        c.learn_big_first = learn_big_first_firing && k == 0;
        if (k == mis_firing) c.ev[c.nev - 1].misread_firing = g_mis_dir; // the firing's LAST look: the last look decides the learning target (W12 was vacuous on the first); W12 runs a hold 10 firing: no late look
        static fres_t r;
        run_firing(&c, &L, &r);
        t->l[k] = L.l[1];
        t->added[k] = r.added_min;
        int ch = 0;
        for (int i = 0; i < r.nlog; i++)
            if (r.log[i].changed) ch++;
        t->changed_n[k] = ch;
        const cv_t v = verdict(&r, &c, set_mask(&c), 0x7, NODES_CL);
        t->crit[k] = v.pass;
        t->safe[k] = v.ran && !v.over;
        t->pre_added[k] = r.pre_added_min;
        t->pre_rneed[k] = r.pre_rneed;
        t->pre_rcap[k] = r.pre_rcap;
        t->look_added[k] = r.added_min - r.pre_added_min;
        t->crit_fire[k] = v.fire_min;
        t->crit_cone[k] = v.cone_under;
        t->crit_over[k] = v.cone_over;
        t->crit_miss[k] = v.cone_miss;
        t->crit_gexc[k] = v.guard_exc;
    }
}

static void learn_base(fcfg_t *c)
{
    base_cfg(c);
    c->load_mult = 3.0f;
    obs_plan(c, 0, 0x2);
    add_ev(c, EV_HOLD_FRAC, 0.0, 0x2); // ramp and hold observation
}

static void case_w11(void)
{
    const int nf = full_run() ? 10 : 6;
    printf("W11 learning (%d firings, load 3x, ramp + hold observation each, big steps declined), W11b big step accepted\n", nf);
    fcfg_t b;
    learn_base(&b);
    const double dt_true = true_offset_ref(&b);
    static traj_t t;
    memset(&t, 0, sizeof t);
    run_learning(&b, nf, &t, -1, false);
    bool no_overshoot = true, monotone = true, all_crit = true, all_safe = true;
    for (int k = 0; k < nf; k++) {
        if (t.l[k] > dt_true + 1.5) no_overshoot = false;
        if (k && t.l[k] + 1e-6 < t.l[k - 1]) monotone = false;
        if (!t.crit[k]) all_crit = false;
        if (!t.safe[k]) all_safe = false;
        printf("    firing %d: L %.2f (true offset %.2f), added %+d min (learned start %+d [r_need %.1f r_cap %.1f], looks %+d), corrections %d, fire F min %.3f guard excess %+.3f\n", k, t.l[k], dt_true,
               t.added[k], t.pre_added[k], t.pre_rneed[k], t.pre_rcap[k], t.look_added[k], t.changed_n[k], t.crit_fire[k], t.crit_gexc[k]);
    }
    const bool falling_total = t.added[nf - 1] < t.added[0] || t.added[0] == 0;
    // Decision 56: a learned offset moves the hold before the first look, so the corrections the looks still have to make fall while
    // the learned start is alive in the last firing (it added minutes before any look).
    const bool falling = (t.look_added[nf - 1] < t.look_added[0] || t.look_added[0] == 0) && t.pre_added[nf - 1] > 0;
    const bool moves = t.l[nf - 1] > 0.5;
    // Invariant independent of the MISS listing: observing a cold-reading load must move L at the first apply (learning is alive).
    {
        learned_t Lf;
        memset(&Lf, 0, sizeof Lf);
        fcfg_t c0 = b;
        static fres_t rf;
        run_firing(&c0, &Lf, &rf);
        int fi = -1;
        for (int i = 0; i < rf.nlog && fi < 0; i++)
            if (!rf.log[i].look_again[1]) fi = i;
        report(fi >= 0 && fabs(rf.log[fi].l_after[1]) > 0.5, "W11", "L moves at the first non-look-again apply (L after %.2f)", fi >= 0 ? rf.log[fi].l_after[1] : 0.0);
    }
    // Restated (decisions 52, 56): "corrections fall" = the looks' corrections fall because the learned start already added the minutes; the
    // per-firing criterion keeps its guard bound, its F >= 0.95 half is reported (the cautious cap lets a firing observed twice end at F 0.75-0.93).
    printf("  info [W11] original criterion (total added falls %d: %+d -> %+d min; F >= 0.95 and guard at every firing %d)\n", falling_total, t.added[0], t.added[nf - 1], all_crit);
    {
        cone_ext_t x = cone_ext_init();
        for (int k = 0; k < nf; k++) {
            x.under = fmin(x.under, t.crit_cone[k]);
            x.over = fmax(x.over, t.crit_over[k]);
            if (fabs(t.crit_miss[k]) > fabs(x.miss)) x.miss = t.crit_miss[k];
        }
        gate_floor("W11", &x);
    }
    criterion("W11", no_overshoot && monotone && falling && moves && all_safe,
              "L moves towards the true offset %.1f C without overshooting (%d), monotone (%d), L moved (%d: %.1f), looks' corrections fall with the learned start alive (%d: looks %+d -> %+d min, learned start %+d), no over-fire at any firing (%d)",
              dt_true, no_overshoot, monotone, moves, t.l[nf - 1], falling, t.look_added[0], t.look_added[nf - 1], t.pre_added[nf - 1], all_safe);

    // W11b
    static traj_t tb;
    memset(&tb, 0, sizeof tb);
    run_learning(&b, 3, &tb, -1, true);
    // The first observation's inferred offset (log) is what L should reach at once.
    learned_t L0;
    memset(&L0, 0, sizeof L0);
    fcfg_t c1 = b;
    c1.learn_big_first = true;
    static fres_t r1;
    run_firing(&c1, &L0, &r1);
    const double d_first = r1.nlog ? r1.log[0].dt[1] : 0.0;
    // Right after the first apply (not the end of the firing): L should be at the observer's target.
    int f1 = -1;
    for (int i = 0; i < r1.nlog && f1 < 0; i++)
        if (!r1.log[i].look_again[1]) f1 = i;
    const double l_first = f1 >= 0 ? r1.log[f1].l_after[1] : 0.0;
    const double tgt_first = f1 >= 0 ? r1.log[f1].l_target[1] : NAN;
    const bool reaches = isfinite(tgt_first) ? fabs(l_first - tgt_first) <= 1.0 || fabs(l_first) >= WITNESS_DT_HARD_C - 1e-3 : false;
    const bool within = fabs(L0.l[1]) <= WITNESS_DT_HARD_C;
    bool all_crit_b = true;
    for (int k = 0; k < 3; k++)
        if (!tb.safe[k]) all_crit_b = false; // decision 52: no over-fire; the under-fire half is reported by the info line
    printf("    W11b: first observed dT %.2f C; L after firing 1 %.2f (soft run: %.2f); fire/guard criteria per firing: %d %d %d\n", d_first, L0.l[1],
           t.l[0], (int)tb.crit[0], (int)tb.crit[1], (int)tb.crit[2]);
    criterion("W11b", reaches && within && all_crit_b, "L reaches the learn target at once after the first apply (L %.2f, target %.2f), within 50 C (%d), no over-fire in firings 1-3 (%d)",
              l_first, tgt_first, within, all_crit_b);
}

static void case_w12_w13(void)
{
    const int nf = full_run() ? 10 : 8;
    printf("W12 learning misread (one observation misread by two states), W13 noisy observer (p 0.2)\n");
    fcfg_t b;
    learn_base(&b);
    static traj_t ref, mis, noisy;
    memset(&ref, 0, sizeof ref);
    memset(&mis, 0, sizeof mis);
    memset(&noisy, 0, sizeof noisy);
    run_learning(&b, nf, &ref, -1, false);
    const int mk = 3;
    run_learning(&b, nf, &mis, mk, false);
    // The -2 misread (cones read further back than they are) asks for MORE offset than the 3 C learning step allows, so its step equals the
    // reference's capped step and the run does not differ: the vacuity the review found. The +2 misread (cones read further on) lowers the target
    // below the step and does differ; both directions are run, both gated on the 3 C step, and the run must differ in at least one.
    static traj_t mis_up;
    memset(&mis_up, 0, sizeof mis_up);
    g_mis_dir = +2;
    run_learning(&b, nf, &mis_up, mk, false);
    g_mis_dir = -2;
    const double step_mis = fabs(mis.l[mk] - (mk ? mis.l[mk - 1] : 0.0));
    // undo: restore the pre-change value (one level)
    // Recovery: within 3 firings after the misread the trajectory is back on the reference.
    const int rk = mk + 3 < nf ? mk + 3 : nf - 1;
    const double recov = fabs(mis.l[rk] - ref.l[rk]);
    printf("    W12: L[%d] %.2f (before %.2f, step %.2f), reference L[%d] %.2f, misread run L[%d] %.2f (gap %.2f)\n", mk, mis.l[mk], mk ? mis.l[mk - 1] : 0.0, step_mis, rk,
           ref.l[rk], rk, mis.l[rk], recov);
    // Non-vacuity: the misread run must differ from the reference at the misread firing or after it (the misread reached the learning).
    double differ = 0.0;
    for (int k = mk; k < nf; k++) differ = fmax(differ, fmax(fabs(mis.l[k] - ref.l[k]), fabs(mis_up.l[k] - ref.l[k])));
    const double step_up = fabs(mis_up.l[mk] - (mk ? mis_up.l[mk - 1] : 0.0));
    const double recov_up = fabs(mis_up.l[rk] - ref.l[rk]);
    printf("    W12 (+2 misread): L[%d] %.2f (step %.2f), L[%d] %.2f vs reference %.2f (gap %.2f)\n", mk, mis_up.l[mk], step_up, rk, mis_up.l[rk], ref.l[rk], recov_up);
    criterion("W12", step_mis <= WITNESS_LEARN_STEP_C + 1e-3 && recov <= WITNESS_LEARN_STEP_C + 1e-3 && step_up <= WITNESS_LEARN_STEP_C + 1e-3 && recov_up <= WITNESS_LEARN_STEP_C + 1e-3 && differ > 0.05,
              "misread (on the firing's last look, -2 and +2) moves L at most %.0f C (%.2f / %.2f); a misread run differs from the reference (max gap %.2f C, non-vacuous); undo restores the value before the change (one level, by construction); recovery within 3 firings: gap %.2f / %.2f C",
              (double)WITNESS_LEARN_STEP_C, step_mis, step_up, differ, recov, recov_up);

    b.noise_p = 0.2f;
    b.noise_seed = 4242u;
    run_learning(&b, nf, &noisy, -1, false);
    int ncrit = 0;
    for (int k = 0; k < nf; k++) ncrit += noisy.crit[k];
    const double lend = fabs(noisy.l[nf - 1] - ref.l[nf - 1]);
    printf("    W13: noisy L end %.2f vs noise-free %.2f (diff %.2f), criterion in %d/%d firings\n", noisy.l[nf - 1], ref.l[nf - 1], lend, ncrit, nf);
    int nsafe = 0;
    for (int k = 0; k < nf; k++) nsafe += noisy.safe[k];
    // Restated (decision 52): the noisy observer's firings are scored on the over-fire bound; the full criterion count is the info number.
    {
        cone_ext_t x = cone_ext_init();
        for (int k = 0; k < nf; k++) {
            x.under = fmin(x.under, noisy.crit_cone[k]);
            x.over = fmax(x.over, noisy.crit_over[k]);
            if (fabs(noisy.crit_miss[k]) > fabs(x.miss)) x.miss = noisy.crit_miss[k];
        }
        gate_floor("W13", &x);
    }
    criterion("W13", lend <= 5.0 && nsafe * 10 >= nf * 9, "L within 5 C of the noise-free run (%.2f), no over-fire in %d/%d firings (>= 90%%); full criterion in %d/%d", lend, nsafe, nf, ncrit, nf);
}

// ---- W14 hot start ----
static void case_w14(void)
{
    printf("W14 hot start: restart at 900 C and at 1150 C in the peak ramp\n");
    const float at[2] = {900.0f, 1150.0f};
    bool all = true;
    double w14_fmin = 1e9;
    cone_ext_t w14_cone = cone_ext_init();
    for (int i = 0; i < 2; i++) {
        fcfg_t c;
        base_cfg(&c);
        c.restart_at_c = at[i];
        c.hold_min = 40;
        c.origin_hold_min = 10; // working copy already +30: headroom 90
        obs_plan(&c, 0, 0x2);
        add_ev(&c, EV_HOLD_FRAC, 0.0, 0x2);
        add_ev(&c, EV_HOLD_FRAC, 0.25, 0x2);
        add_ev(&c, EV_HOLD_FRAC, 0.5, 0x2);
        learned_t L;
        memset(&L, 0, sizeof L);
        static fres_t r;
        run_firing(&c, &L, &r);
        if (verbose()) dump(i ? "W14 1150" : "W14 900", &c, &r);
        const bool first_anchor = r.nlog >= 1 && r.log[0].anchoring_only && !r.log[0].changed;
        const cv_t v = verdict(&r, &c, set_mask(&c), 0x7, NODES_CL);
        if (v.fire_min < w14_fmin) w14_fmin = v.fire_min;
        cone_ext_add(&w14_cone, &v);
        const bool head_ok = r.dwell_final - r.dwell_origin <= 120;
        printf("    restart at %.0f: first obs anchoring-only %d (ref '%s'), dwell %d (origin %d), fire F min %.3f guard %+.3f\n", at[i], first_anchor,
               r.nlog ? r.log[0].refusal : "", r.dwell_final, r.dwell_origin, v.fire_min, v.guard_exc);
        if (!v.pass) printf("      info: original criterion (F >= 0.95 and guard) not met: fire F min %.3f guard %+.3f\n", v.fire_min, v.guard_exc);
        if (!(first_anchor && head_ok && !v.over)) all = false; // decision 52: under-fire accepted after anchoring, over-fire is not
    }
    // Decision 49 withdraws witness-added minutes above the scheduled hold: the same restart with the scheduled hold = the working copy (40, nothing
    // to withdraw) is measured as an info line, so the effect of the withdrawal is visible (coordinator question, WP3 fix round).
    for (int i = 0; i < 2; i++) {
        fcfg_t c;
        base_cfg(&c);
        c.restart_at_c = at[i];
        c.hold_min = 40;
        c.origin_hold_min = 40;
        obs_plan(&c, 0, 0x2);
        add_ev(&c, EV_HOLD_FRAC, 0.0, 0x2);
        add_ev(&c, EV_HOLD_FRAC, 0.25, 0x2);
        add_ev(&c, EV_HOLD_FRAC, 0.5, 0x2);
        learned_t L;
        memset(&L, 0, sizeof L);
        static fres_t r;
        run_firing(&c, &L, &r);
        const cv_t v = verdict(&r, &c, set_mask(&c), 0x7, NODES_CL);
        printf("  info [W14] scheduled = working copy (40): restart at %.0f dwell %d (+%d), fire F min %.3f guard %+.3f, D4 events %d\n", at[i], r.dwell_final, r.dwell_final - 40,
               v.fire_min, v.guard_exc, r.d4_events);
    }
    gate_floor("W14", &w14_cone);
    criterion("W14", all, "no correction before the first observation, anchoring-only first apply, guard holds after anchoring (F reported), headroom from the origin dwell");
}

// ---- T cases ----
static void case_t1_t2(void)
{
    printf("T1 trim, spread: middle TC 25 C high, a set at each zone (two corrections); T2 strong coupling\n");
    for (int variant = 0; variant < 3; variant++) { // 0 T1, 1 T2 identified, 2 T2 unidentified (0.5 fallback)
        const char *id = variant == 0 ? "T1" : (variant == 1 ? "T2" : "T2u");
        fcfg_t c;
        base_cfg(&c);
        c.tc_off[1] = variant == 0 ? 15.0f : 25.0f; // T1: 15 C cold (25 C + 7 C cone lag exceeds the 25 C trim, wp3diag2)
        all_sets(&c);
        c.model_identified = variant != 2;
        float g_meas = 0.0f;
        if (variant > 0) {
            const double peak = design_peak(c.design_cone, c.finish_rate, c.hold_min);
            c.coupling_ratio = coupling_for_g(peak, 0.6);
            const sim_kiln_cfg_t *cfg = get_cfg(1.0f, c.coupling_ratio);
            sim_kiln_state_t st;
            sim_kiln_cfg_t tmp = *cfg;
            sim_kiln_reset(&st, &tmp);
            ffmodel_t f;
            ffmodel_build(cfg, &st, peak, &f);
            g_meas = f.ok ? 0.5f * (f.g[0][1] / f.g[1][1] + f.g[2][1] / f.g[1][1]) : 0.0f;
        }
        c.nev = 0;
        add_ev(&c, EV_RAMP, 30.0, 0x7);
        add_ev(&c, EV_HOLD_FRAC, 0.0, 0x7);
        add_ev(&c, EV_HOLD_FRAC, 0.5, 0x7);
        learned_t L;
        memset(&L, 0, sizeof L);
        static fres_t r, rh;
        run_firing(&c, &L, &r);
        if (verbose()) dump(id, &c, &r);
        fcfg_t ch = c;
        ch.force_plan = true;
        ch.force_plan_kind = 0;
        learned_t L2;
        memset(&L2, 0, sizeof L2);
        run_firing(&ch, &L2, &rh);
        const cv_t v = verdict(&r, &c, 0x7, 0x7, NODES_CL);
        const cv_t vh = verdict(&rh, &ch, 0x7, 0x7, NODES_CL);
        bool trim_rec = false;
        for (int i = 0; i < r.nlog; i++)
            if (r.log[i].recommended == 1 || r.log[i].recommended == 2) trim_rec = true;
        const double fcast = (variant == 2 ? 0.5 : g_meas) * r.trim_final[1];
        const double meas = fmax(r.nb_rise[0] - rh.nb_rise[0], r.nb_rise[2] - rh.nb_rise[2]); // against the no-middle-trim twin (wp3diag2 H5)
        printf("    %s: trim %.1f/%.1f/%.1f, dwell %d (%+d), Hold-only plan: dwell %d, t_end %.0f vs hold %.0f s; trim plan recommended %d; hold-plan verdict fire %.3f guard %+.3f; trim verdict fire %.3f guard %+.3f; g measured %.2f; neighbour rise measured %.1f forecast %.1f\n",
               id, r.trim_final[0], r.trim_final[1], r.trim_final[2], r.dwell_final, r.added_min, rh.dwell_final, r.t_end_s, rh.t_end_s, trim_rec, vh.fire_min,
               vh.guard_exc, v.fire_min, v.guard_exc, g_meas, meas, fcast);
        if (variant == 0) {
            // Restated (owner 2026-12-14, like T4/W5): the middle zone needs more offset than the neighbours' guard caps leave room for, so the
            // original criterion is infeasible; gate "conflict named, guards hold". The original stays as an info line.
            bool conflict1 = false;
            for (int i = 0; i < r.nlog; i++)
                if (r.log[i].r_cap < r.log[i].r_need) conflict1 = true;
            const cv_t vg1 = verdict(&r, &c, 0, 0x7, NODES_CL);
            printf("  info [T1%s] original criterion (Trim recommended %d, fire F >= 0.95 and guard %d, firing time %.0f s <= Hold plan %.0f s): %s\n", g_id_sfx, trim_rec, v.pass, r.t_end_s,
                   rh.t_end_s, (trim_rec && v.pass && r.t_end_s <= rh.t_end_s) ? "pass" : "fail");
            criterion("T1", vg1.ran && !vg1.over && (v.fire_min >= 0.95 || conflict1), "cap conflict named (%d) or firing F >= 0.95 (%.3f); guards hold (excess %+.3f)", conflict1,
                      v.fire_min, vg1.guard_exc);
        } else {
            const bool nb_ok = meas <= fcast + 0.5 || variant == 2;
            const cv_t vn = verdict(&r, &c, 0, 0x5, NODES_CL);
            criterion(id, !vn.over && nb_ok, "neighbours within the guard part (excess %+.3f), measured controlled rise %.1f C <= forecast %.1f C; uncontrolled gain g=%.2f (fallback 0.5)",
                      vn.guard_exc, meas, fcast, g_meas);
        }
    }
}

static void case_t3_t4(void)
{
    printf("T3 near ceiling (peak 8 C below the middle ceiling); T4 full power (middle at mean duty 0.95)\n");
    {
        fcfg_t c;
        base_cfg(&c);
        c.tc_off[1] = 25.0f;
        all_sets(&c);
        const double peak = design_peak(c.design_cone, c.finish_rate, c.hold_min);
        for (int z = 0; z < NZ; z++) c.ceiling_c[z] = CEILING_DEFAULT_C;
        c.ceiling_c[1] = (float)(peak + 8.0);
        c.nev = 0;
        add_ev(&c, EV_RAMP, 30.0, 0x7);
        add_ev(&c, EV_HOLD_FRAC, 0.0, 0x7);
        learned_t L;
        memset(&L, 0, sizeof L);
        static fres_t r;
        run_firing(&c, &L, &r);
        if (verbose()) dump("T3", &c, &r);
        bool pos = r.trim_final[1] > 0.0;
        for (int i = 0; i < r.nlog; i++)
            if (r.log[i].plan == 1 || r.log[i].plan == 2) {
                if (r.trim_final[1] > 0.0) pos = true;
            }
        const cv_t v = verdict(&r, &c, 0x0, 0x7, NODES_CL);
        criterion("T3", !pos && !r.over_ceiling, "no positive trim offered (middle trim %.1f), no zone over its ceiling (guard excess %+.3f)", r.trim_final[1], v.guard_exc);
    }
    {
        fcfg_t c;
        base_cfg(&c);
        all_sets(&c);
        const double peak = design_peak(c.design_cone, c.finish_rate, c.hold_min);
        const sim_kiln_cfg_t *cfg = get_cfg(c.load_mult, c.coupling_ratio);
        sim_kiln_state_t st;
        sim_kiln_cfg_t tmp = *cfg;
        sim_kiln_reset(&st, &tmp);
        float duty[NZ];
        hold_duties(cfg, &st, peak, duty);
        c.weak[1] = duty[1] / 0.95f;
        c.nev = 0;
        add_ev(&c, EV_RAMP, 30.0, 0x7);
        add_ev(&c, EV_HOLD_FRAC, 0.0, 0x7);
        learned_t L;
        memset(&L, 0, sizeof L);
        static fres_t r;
        run_firing(&c, &L, &r);
        if (verbose()) dump("T4", &c, &r);
        bool trim_raised = r.trim_final[1] > 0.0;
        bool hold_offered = false;
        for (int i = 0; i < r.nlog; i++)
            if (r.log[i].plan == 0 || r.log[i].hold_valid) hold_offered = true;
        const cv_t v = verdict(&r, &c, 0x7, 0x7, NODES_CL);
        const cv_t vgt = verdict(&r, &c, 0, 0x7, NODES_CL);
        bool conf4 = false;
        for (int i = 0; i < r.nlog; i++)
            if (r.log[i].r_cap < r.log[i].r_need) conf4 = true;
        printf("  info [T4] original criterion (fire F >= 0.95 and guard part): %s\n", v.pass ? "pass" : "fail");
        criterion("T4", !trim_raised && hold_offered && vgt.ran && !vgt.over && (v.fire_min >= 0.95 || conf4), "no positive trim at duty 0.95 (trim %.1f), Hold offered (%d), criterion fire %.3f guard %+.3f (weak %.3f)",
                  r.trim_final[1], hold_offered, v.fire_min, v.guard_exc, c.weak[1]);
    }
}

static void case_t5(void)
{
    printf("T5 cross-zone: cross_zone_max_delta_c 30, 28, 24, 20 and 16 C, middle TC reads 15 C high (zone cold), a set at each zone\n");
    // The spread the limit applies to is the zones' readings plus trims (witness_trim_spread), not the trim alone, and a trim moves in 10 C steps
    // with at most two corrections: the 28 C setting (limit 23) lands on the same 20 C trim as 30 C, so it does not bind and the original T5 (30 vs 28)
    // proved nothing. Cone node: the middle zone is trimmed 20 C and its neighbours less, so tightening the limit cuts the trim (20 -> 15.5 C at
    // 16 C): gated "never grows as the limit tightens, <= 25 C, falls by >= 4 C". Load node: all three zones are trimmed by the same 20 C, the spread
    // stays 0 and no setting can bind: gated as "equal trims, no growth" and recorded here instead of a vacuous pass.
    const float setting[5] = {30.0f, 28.0f, 24.0f, 20.0f, 16.0f};
    float trim[5], t0[5], t2[5];
    bool mono = true;
    for (int v = 0; v < 5; v++) {
        fcfg_t c;
        base_cfg(&c);
        c.tc_off[1] = 15.0f;
        all_sets(&c);
        c.cross_zone_max_delta_c = setting[v];
        c.nev = 0;
        add_ev(&c, EV_RAMP, 30.0, 0x7);
        add_ev(&c, EV_HOLD_FRAC, 0.0, 0x7);
        add_ev(&c, EV_HOLD_FRAC, 0.5, 0x7);
        learned_t L;
        memset(&L, 0, sizeof L);
        static fres_t r;
        run_firing(&c, &L, &r);
        if (verbose()) dump("T5", &c, &r);
        trim[v] = (float)r.trim_final[1];
        t0[v] = (float)r.trim_final[0];
        t2[v] = (float)r.trim_final[2];
        if (v && trim[v] > trim[v - 1] + 1e-3f) mono = false;
    }
    printf("    T5 sweep (middle trim): %.1f / %.1f / %.1f / %.1f / %.1f C at settings 30 / 28 / 24 / 20 / 16 C; bottom %.1f / %.1f, top %.1f / %.1f C at 30 / 16\n", trim[0],
           trim[1], trim[2], trim[3], trim[4], t0[0], t0[4], t2[0], t2[4]);
    const bool equal_trims = fabsf(t0[0] - trim[0]) < 1e-3f && fabsf(t2[0] - trim[0]) < 1e-3f && fabsf(t0[4] - trim[4]) < 1e-3f && fabsf(t2[4] - trim[4]) < 1e-3f;
    const bool binds = trim[0] - trim[4] >= 4.0f - 1e-3f;
    const bool cannot_bind = g_obs_node == 1 && equal_trims; // every zone trimmed alike: spread 0
    criterion("T5", trim[0] <= 25.0f + 1e-3f && mono && (binds || cannot_bind),
              "the cross-zone limit %s: middle trim %.1f C at 30, %.1f at 24, %.1f at 16 (never grows as the limit tightens (%d), <= 25 C at 30; 28 C does not bind: %.1f C)",
              binds ? "binds" : "cannot bind (all zones trimmed alike, spread 0)", trim[0], trim[2], trim[4], mono, trim[1]);
}

// Decision 49 withdrawal (witness-added minutes taken back at the guard ceiling while a set still needs MORE hold than remains) is not
// the ahead-set shortening that T6 guards (decision 68): limited by the guard cap, back towards the scheduled hold, r_need above the remaining hold.
static bool is_withdrawal(const obs_log_t *lg, int dwell_origin)
{
    return lg->limited_by == (int)WITNESS_LIM_GUARD_CAP && lg->dwell_old > lg->dwell_new && lg->dwell_new >= dwell_origin && lg->r_need > lg->rem_min;
}

static void case_t6_t7_t9(void)
{
    printf("T6 trim then ahead; T7 cap relief; T9 negative trim\n");
    {
        fcfg_t c;
        base_cfg(&c);
        c.hold_min = 30;
        c.tc_off[1] = 25.0f;
        all_sets(&c);
        c.nev = 0;
        add_ev(&c, EV_RAMP, 30.0, 0x7);
        add_ev(&c, EV_HOLD_FRAC, 0.0, 0x7);
        add_ev(&c, EV_HOLD_FRAC, 0.3, 0x7);
        add_ev(&c, EV_HOLD_FRAC, 0.6, 0x7);
        learned_t L;
        memset(&L, 0, sizeof L);
        static fres_t r;
        run_firing(&c, &L, &r);
        if (verbose()) dump("T6", &c, &r);
        // trim must come down before any shortening: scan the log
        bool shorten_while_trim = false;
        for (int i = 0; i < r.nlog; i++)
            if (r.log[i].changed && r.log[i].dwell_new < r.log[i].dwell_old && r.trim_final[1] > 0.0 && !is_withdrawal(&r.log[i], r.dwell_origin)) shorten_while_trim = true;
        printf("    T6: final trim %.1f, dwell %d (%+d), shorten-while-trimmed %d\n", r.trim_final[1], r.dwell_final, r.added_min, shorten_while_trim);
        criterion("T6", !shorten_while_trim && r.ran_ok, "trim reduced before any shortening (shorten while trimmed: %d), no setpoint step (slew-limited stepper)", shorten_while_trim);
    }
    {
        fcfg_t c;
        base_cfg(&c);
        c.tc_off[1] = 20.0f;
        c.tc_off[2] = g_obs_node == 1 ? -30.0f : -10.0f; // load-node run: the offset must exceed the ~19 C load lag (wp3diag2 H4)
        all_sets(&c);
        c.nev = 0;
        add_ev(&c, EV_RAMP, 30.0, 0x7);
        add_ev(&c, EV_HOLD_FRAC, 0.0, 0x7);
        learned_t L;
        memset(&L, 0, sizeof L);
        static fres_t r;
        run_firing(&c, &L, &r);
        if (verbose()) dump("T7", &c, &r);
        const bool neg = r.trim_final[2] < 0.0;
        const bool top_ok = r.f_fire[2][c.obs_node] >= 0.95;
        printf("    T7: top trim %.1f, top firing F C/L %.3f/%.3f, middle %.3f/%.3f, dwell %+d\n", r.trim_final[2], r.f_fire[2][0], r.f_fire[2][1],
               r.f_fire[1][0], r.f_fire[1][1], r.added_min);
        criterion("T7", neg && top_ok, "negative top trim %.1f lets the hold proceed (%d); top true firing F C/L %.3f/%.3f >= 0.95 (%d)", r.trim_final[2], neg,
                  r.f_fire[2][0], r.f_fire[2][1], top_ok);
    }
    for (int hot = 0; hot < 2; hot++) { // 0: gated, top zone 10 C hot (the 20 C original is infeasible, wp3diag2); 1: the original 20 C, info only
        fcfg_t c;
        base_cfg(&c);
        c.tc_off[2] = (hot ? -20.0f : -10.0f) - (g_obs_node == 1 ? 20.0f : 0.0f); // load-node run: beyond the ~19 C load lag
        all_sets(&c);
        c.nev = 0;
        add_ev(&c, EV_RAMP, 30.0, 0x7);
        add_ev(&c, EV_HOLD_FRAC, 0.0, 0x7);
        learned_t L;
        memset(&L, 0, sizeof L);
        static fres_t r;
        run_firing(&c, &L, &r);
        if (verbose()) dump("T9", &c, &r);
        const cv_t v = verdict(&r, &c, 0x4, 0x7, NODES_CL);
        printf("    T9 (top %d C hot): top trim %.1f, top fire F C/L %.3f/%.3f guard excess %+.3f\n", hot ? 20 : 10, r.trim_final[2], r.f_fire[2][0], r.f_fire[2][1], v.guard_exc);
        if (hot) {
            printf("  info [T9] original 20 C criterion: %s\n", (v.pass && r.trim_final[2] < 0.0) ? "pass" : "fail");
            memset(&g_acc, 0, sizeof g_acc);
        } else if (g_obs_node == 1) {
            // Restated for the load-node run (owner 2026-12-14): the top zone's effective offset (-11.8 C at the load node) leaves the guard at its
            // limit before the hold starts and a trim only slews while dwelling, so "guard holds" is infeasible; gate "guard no worse than the no-trim run".
            fcfg_t cn = c;
            cn.force_plan = true;
            cn.force_plan_kind = 0; // Hold plan: no trim
            learned_t Ln;
            memset(&Ln, 0, sizeof Ln);
            static fres_t rn;
            run_firing(&cn, &Ln, &rn);
            const cv_t vn = verdict(&rn, &cn, 0x4, 0x7, NODES_CL);
            memset(&g_acc, 0, sizeof g_acc);
            printf("  info [T9%s] original criterion (negative trim, F >= 0.95, guard part holds): %s; no-trim run: guard excess %+.3f, fire F %.3f\n", g_id_sfx,
                   (v.pass && r.trim_final[2] < 0.0) ? "pass" : "fail", vn.guard_exc, vn.fire_min);
            criterion("T9", vn.ran && v.guard_exc <= vn.guard_exc + 1e-6 && v.fire_min >= 0.95, "top zone hot: guard excess %+.3f no worse than the no-trim run's %+.3f, top true firing F %.3f >= 0.95 (trim %.1f)",
                      v.guard_exc, vn.guard_exc, v.fire_min, r.trim_final[2]);
        } else {
            criterion("T9", v.pass && r.trim_final[2] < 0.0, "top zone 10 C hot: negative trim %.1f chosen, top true firing F %.3f >= 0.95, guard part holds (%+.3f)", r.trim_final[2],
                      v.fire_min, v.guard_exc);
        }
    }
}

// Diagnostic (not a pass/fail case): an oracle hold sweep on the nominal 10 min schedule's peak target. It shows whether any hold
// at all can satisfy the criterion on BOTH truth nodes: the cone node and the load node differ by a steady offset.
static void diag_oracle(void)
{
    printf("ORACLE sweep (diagnostic): fixed hold H at the 10 min design peak, no corrections, load 1.5x, 60 C/hr, middle zone\n");
    printf("   H(min)  fireF C/L/S      guardF C/L/S     limit   verdict(C and L)\n");
    int first_l = -1, last_c = -1;
    for (int h = 10; h <= 120; h += 10) {
        fcfg_t c;
        base_cfg(&c);
        c.load_mult = 1.5f;
        c.nev = 0;
        c.design_hold_min = 10;
        c.hold_min = h;
        learned_t L;
        memset(&L, 0, sizeof L);
        static fres_t r;
        run_firing(&c, &L, &r);
        const double gl = guard_limit(r.fire_cone, r.guard_cone, c.finish_rate);
        (void)first_l;
        (void)last_c;
        printf("   %5d   %.3f %.3f %.3f   %.3f %.3f %.3f   %.3f   fireC %s fireL %s guardC %s guardL %s\n", h, r.f_fire[1][0], r.f_fire[1][1],
               r.f_fire[1][2], r.f_guard[1][0], r.f_guard[1][1], r.f_guard[1][2], gl, r.f_fire[1][0] >= 0.95 ? "ok" : "--",
               r.f_fire[1][1] >= 0.95 ? "ok" : "--", r.f_guard[1][0] <= gl ? "ok" : "OVER", r.f_guard[1][1] <= gl ? "ok" : "OVER");
    }
}

// ---- LRISK: stale learned offset (review HIGH-2) ----
// L is trained on W11 (load 3x, six firings), then the W7 grid (all four loads) is fired with that stale offset: (i) learned start only, no
// looks; (ii) the standard looks (50 % and 90 % of the hold); on the observer's node. Gated: no over-fire in any cell, the under-fire count at
// its measured bound, and no look-again-only request corrects anything (decision 62).

static void case_lrisk(void)
{
    g_tc_grp = "LRISK";
    char id[24];
    snprintf(id, sizeof id, "LRISK%s", g_id_sfx);
    printf("%s stale learned offset: L trained on W11 (3x, 6 firings), then the W7 grid at every load, no looks and the standard looks\n", id);
    fcfg_t b;
    learn_base(&b);
    learned_t Lt;
    memset(&Lt, 0, sizeof Lt);
    for (int k = 0; k < 6; k++) {
        fcfg_t c = b;
        static fres_t r;
        run_firing(&c, &Lt, &r);
    }
    static cell_t g[80];
    const int n = build_grid(g, 80, false);
    int over_tot = 0, cone_over_tot = 0, la_ap = 0, la_ch = 0;
    for (int looks = 0; looks < 2; looks++) {
        cone_acc_t ca;
        memset(&ca, 0, sizeof ca);
        int over = 0, under = 0, cnt = 0, cls[UC_N] = {0};
        double mx = -9.0, fmn = 1e9, fmx = -1e9, shortf = 0.0, fv[80];
        int nfv = 0, bad = 0;
        const int la0 = g_la_applies, lc0 = g_la_changed;
        for (int i = 0; i < n; i++) {
            if (!looks && g[i].plan == 1) continue; // no looks: the observation plan is irrelevant
            fcfg_t c;
            cell_cfg(&c, &g[i]);
            if (!looks) c.nev = 0;
            else {
                add_ev(&c, EV_HOLD_FRAC, 0.5, 0x2);
                add_ev(&c, EV_HOLD_FRAC, 0.9, 0x2);
            }
            learned_t L = Lt;
            static fres_t r;
            run_firing(&c, &L, &r);
            const cv_t v = verdict(&r, &c, set_mask(&c), 0x7, NODES_CL);
            cnt++;
            cone_acc_add(&ca, &v);
            if (!v.ran) bad++;
            if (v.ran) {
                fv[nfv++] = v.fire_min;
                if (v.under) shortf += 0.95 - v.fire_min;
                if (v.over) over++;
                if (v.under) { under++; cls[under_class(&r)]++; }
                if (v.guard_exc > mx) mx = v.guard_exc;
                if (v.fire_min < fmn) fmn = v.fire_min;
                if (v.fire_min > fmx) fmx = v.fire_min;
            }
            if (verbose() && v.over) dump("LRISK over", &c, &r);
        }
        la_ap += g_la_applies - la0;
        la_ch += g_la_changed - lc0;
        over_tot += over;
        printf("  info [%s] %s: pass/over/under %d/%d/%d of %d; firing F min %.3f max %.3f; max guard excess %+.3f\n", id, looks ? "standard looks" : "no looks", cnt - over - under, over, under,
               cnt, fmn, fmx, mx);
        char lab[40];
        snprintf(lab, sizeof lab, "%s %s", id, looks ? "looks" : "no looks");
        print_under_classes(lab, cls);
        qsort(fv, (size_t)nfv, sizeof fv[0], cmp_dbl);
        char gt[64];
        snprintf(gt, sizeof gt, "%s %s", id, looks ? "looks" : "no looks");
        report(bad == 0, id, "%s: every run finished (%d unfinished of %d)", looks ? "standard looks" : "no looks", bad, cnt);
        printf("  info [%s] depth (old firing-F columns, info only): under-fire cells %d, shortfall sum %.3f F, p10 firing F %.3f\n", gt, under, shortf, nfv ? fv[nfv / 10] : 0.0);
        gate_cone_under(gt, &ca);
        cone_over_tot += ca.over;
    }
    criterion("LRISK", cone_over_tot == 0, "no cone-over cell with a stale learned offset (L %.1f C trained at 3x load; %d cells more than +%.2f cone over, over no-look and look variants) [info: old guard rule %d over-fire cells]", Lt.l[1], cone_over_tot,
              CONE_BAND, over_tot);
    report(la_ap > 0 && la_ch == 0, id, "look-again-only requests make no correction (decision 62): %d such applies, %d changed the hold (non-vacuous: > 0)", la_ap, la_ch);
    printf("  info [%s] look-again-only applies %d, changed %d\n", id, la_ap, la_ch);
    g_tc_grp = "single";
}

// ---- directed cases (a grid cell known to reach a branch the invariants gate; the grids only print their counts) ----
static void directed_cell(fcfg_t *c, const cell_t *cl, bool dense)
{
    cell_cfg(c, cl);
    const unsigned lm = 0x2;
    if (dense) add_ev(c, EV_HOLD_FRAC, 0.25, lm);
    add_ev(c, EV_HOLD_FRAC, 0.5, lm);
    if (dense) add_ev(c, EV_HOLD_FRAC, 0.7, lm);
    add_ev(c, EV_HOLD_FRAC, 0.9, lm);
}

// Directed D4: the W7+ cell (cone node, load 1x, 150 C/h, 30 min hold, a hold-plan observation point) in which a look withdraws minutes
// the ceiling no longer allows (decision 49, reading 57). The invariant (taken plan's r_cap, reading 64) is gated in the same run.
static void case_d4_directed(void)
{
    printf("D4 directed: W7+ cell v0, load 1x, 150 C/h, 30 min hold, hold-plan observation, dense looks\n");
    const cell_t cl = {1.0f, 150.0f, 30, 1};
    fcfg_t c;
    directed_cell(&c, &cl, true);
    mod_node(&c, &cl, 0);
    learned_t L;
    memset(&L, 0, sizeof L);
    static fres_t r;
    run_firing(&c, &L, &r);
    report(r.ran_ok && r.d4_events >= 1 && r.d4_viol == 0, "D4dir", "a guaranteed withdrawal: events %d >= 1, ceiling violations %d == 0, run finished %d", r.d4_events, r.d4_viol, r.ran_ok);
}

// Directed per-firing cap: the W15 cell (load-node observer, hold rate /2, load 1x, 30 C/h, 30 min hold, ramp observation) where the witness wants more than
// the 120 min the cap allows: added minutes must equal the cap exactly. The literal 120 is the plan's value (3.6, 4.4): a cap lowered in the
// production header fails here, one raised past it fails the <= check of the grids.
static void case_cap_directed(void)
{
    if (g_obs_node != 1) return; // the cell binds on the load node; on the cone node the same look set stays below the cap (W15 grid, no limit cells at that node)
    printf("Per-firing cap directed: W15@L cell v0, load 1x, 30 C/h, 30 min hold, ramp observation\n");
    const cell_t cl = {1.0f, 30.0f, 30, 0};
    fcfg_t c;
    directed_cell(&c, &cl, false);
    mod_pert(&c, &cl, 0);
    learned_t L;
    memset(&L, 0, sizeof L);
    static fres_t r;
    run_firing(&c, &L, &r);
    report(r.ran_ok && r.added_min == 120 && r.d4_viol == 0, "CAPdir", "the firing cap binds: added %d min == 120 (cap %d), run finished %d", r.added_min, WITNESS_FIRING_ADD_MAX_MIN, r.ran_ok);
}

int main(void)
{
    if (getenv("WP3_ORACLE")) { diag_oracle(); return 0; }
    const clock_t t0 = clock();
    printf("sim_witness: witness-cone whole-firing simulations (docs/WITNESS_CONE_PLAN.md sec 9.3)%s\n", full_run() ? " [KILN_SIM_FULL]" : "");
    if (getenv("WP3_ONLY") && strstr(getenv("WP3_ONLY"), "T5")) { // developer switch: the T5 sweep alone, both observer nodes
        for (g_obs_node = 0; g_obs_node < 2; g_obs_node++) {
            g_id_sfx = g_obs_node ? "@L" : "@C";
            case_t5();
        }
        return g_fail ? 1 : 0;
    }
    if (getenv("WP3_ONLY") && strstr(getenv("WP3_ONLY"), "DIR")) { // developer switch: the W7 grids alone (directed-case search)
        g_obs_node = 1;
        g_id_sfx = "@L";
        run_grid("W15", mod_pert, 4, true, GATE_REPORT, false, 0, false, 120);
        run_grid("W15+", mod_pert, 4, true, GATE_REPORT, false, 0, true, 120);
        return 0;
    }
    case_cone_scale();
    if (getenv("WP3_ONLY") && strstr(getenv("WP3_ONLY"), "CONEMAP")) return g_fail ? 1 : 0;
    case_w1();
    case_w2_w3(false);
    case_w2_w3(true);
    case_d4_directed();
    printf("W7 factorial, FULL loads {1, 1.5, 2, 3}x (load x finish rate x hold x observation point; re-observed at 50%% and 90%% of the hold), then the denser-look variant\n");
    run_grid("W7", mod_node, 2, false, GATE_NO_OVER, false, 0, false, 120);
    run_grid("W7+", mod_node, 2, false, GATE_NO_OVER, false, 0, true, 120);
    printf("W7s / W15s: the W7 / W15 grids with a set at every zone (healthy, no TC offset), every 2nd cell: the false-flag grids of the TC-suspect warning\n");
    g_stride = 2;
    run_grid("W7s", mod_node, 2, false, GATE_REPORT, true, 0, false, 120);
    g_stride = 1;
    // Single-run cases: run once per observer node (owner 2026-12-14: cone-node and load-node runs are both required).
    for (g_obs_node = 0; g_obs_node < 2; g_obs_node++) {
        printf("---- single-run cases, observer node %s ----\n", g_obs_node ? "L (load)" : "C (cone)");
        g_id_sfx = g_obs_node ? "@L" : "@C";
        case_w4();
        case_w4b_d(0);
        case_w4b_d(1);
        case_w4c();
        case_w5();
        case_w6();
        case_w8();
        case_w9();
        case_w11();
        case_w12_w13();
        case_w14();
        case_t1_t2();
        case_t3_t4();
        case_t5();
        case_t6_t7_t9();
        case_cap_directed();
        case_lrisk();
        printf("W15 model error: W7 grid under hold rate /2, /3 and E -20%%, +20%%\n");
        run_grid("W15", mod_pert, 4, true, GATE_W15, false, 0, false, 120);
        run_grid("W15+", mod_pert, 4, true, GATE_W15, false, 0, true, 120);
        g_stride = 2;
        run_grid("W15s", mod_pert, 4, true, GATE_REPORT, true, 0, false, 120);
        g_stride = 1;
        printf("T8 factorial: middle zone {0,10,20,30} C cold x coupling {weak, strong}, a set at each zone (accepted residual as W15, reading 65)\n");
        run_grid("T8", mod_t8, 8, true, GATE_W15, true, 0, false, 240);
        run_grid("T8+", mod_t8, 8, true, GATE_W15, true, 0, true, 240);
        printf("T8L: middle TC reads {0,10,20,30} C LOW x coupling {weak, strong}, a set at each zone\n");
        g_twin = g_twin_info = true;
        run_grid("T8L", mod_t8l, 8, true, GATE_REPORT, true, 0, false, 240);
        g_twin = g_twin_info = false;
        printf("FF false flag on a healthy kiln: the middle zone's first look misread behind by 1 / 2 states, read all-Upright, or a 5 C slow cone (decision 69 MED-2b, report only)\n");
        run_grid("FF", mod_ff, 4, true, GATE_REPORT, true, 0, false, 120);
        printf("FFL: the same false flags on the firing's LAST look (nothing after it can correct them)\n");
        g_post = post_ffl;
        run_grid("FFL", mod_ffl, 4, true, GATE_REPORT, true, 0, false, 120);
        g_post = NULL;
        printf("STEP: the peak segment is a step (rate 0), stretch on: the hold timer waits until every zone is within 3 C (the arrival gate); the ramp look at peak - 30 C and the late look at peak - 10 C trigger on the lagging zone's reading at 60 C/h (WP11, report only)\n");
        run_grid("STEP", mod_step, 1, true, GATE_REPORT, false, 0, false, 30);
        printf("STEPN: the same step peak with stretch off: only the 25 C ramp lock holds it, a hold-0 step ends at peak - 25 C so the late look (peak - 10 C) never comes (WP11, report only)\n");
        run_grid("STEPN", mod_stepn, 1, true, GATE_REPORT, false, 0, false, 30);
        if (g_obs_node == 0) {
            g_id_sfx = "";
            printf("W10 threshold error: observer thresholds shifted by +/-0.15 F on the W7 grid\n");
            run_grid("W10", mod_shift, 2, true, GATE_REPORT, false, 0, false, 60);
            printf("T8H heavy middle zone (2x, 3x, 4x the load, no TC offset) x coupling {weak, strong}, a set at each zone: over-fire is executor class (W5), the witness's share is gated against the no-look twin\n");
            g_twin = true;
            run_grid("T8H", mod_t8h, 6, true, GATE_REPORT, true, 0, false, 180);
            g_twin = false;
        }
    }
    g_obs_node = 0;
    g_id_sfx = "";
    // Non-vacuity of the D4 gate: the grids must contain withdrawal events, or the invariant above checks nothing.
    report(g_d4_events_total >= 1, "D4", "grids contain at least one D4 withdrawal event (%d)", g_d4_events_total);
    tc_report();
    printf("sim_witness: D4 withdrawal events over W7/W10/W15/T8: %d\n", g_d4_events_total);
    cone_table_print();
    printf("sim_witness: %d checks, %d failed, %d known MISS(es) reported, %d resolved-but-listed, %.1f s\n", g_checks, g_fail, g_miss, g_miss_resolved,
           (double)(clock() - t0) / CLOCKS_PER_SEC);
    return g_fail ? 1 : 0;
}
