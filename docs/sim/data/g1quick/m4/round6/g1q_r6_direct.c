/* G1QUICK-M4 round 6 direct driver (written anew). Builds against thermal_guard.c of either tree:
 *   cl /I<control dir> g1q_r6_direct.c thermal_guard.c            (this tree)
 *   cl /DR5BUILD ...                                              (the round 5 tree, before this round)
 *   cl /DDEVBUILD ...                                              (origin/dev tree, no probe fields)
 * Modes (one line per case on stdout, identical format for both builds, compared by g1q_r6_compare.py):
 *   fire N seed   healthy weak plants: the executor's PI loop drives a first-order plant, model hold 0.85..1.1 x the true hold. "F id trip_s probes"
 *   stuck N seed  reading stuck 15..40 C under the setpoint, duty ramping to the rail. "S id trip_s probes"
 *   grid          the round 5 grid (3404 cases) of flat noisy readings 25 C low. "G id trip_s probes"
 *   cut N seed    stuck cases whose probe is cut (g1_probe_ok false for one tick) 1..400 s after it starts. "C id trip_s probes"
 * The executor emulation: the tick after the guard sets g1_probe the command is 1.0 and (this tree) g1_pid_duty carries the PID duty. */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include "thermal_guard.h"

static unsigned long long rs;
static double rnd(void) { rs = rs * 6364136223846793005ULL + 1442695040888963407ULL; return (double)(rs >> 11) / 9007199254740992.0; }
static double rr(double a, double b) { return a + (b - a) * rnd(); }

static void cfg_init(thermal_guard_cfg_t *c, float win, float sanity)
{
    memset(c, 0, sizeof *c); c->max_temp_c = 1400; c->min_temp_c = -20; c->sanity_rate_c_per_min = sanity; c->climb_window_floor_s = win;
}
static void in_init(thermal_guard_input_t *in, float dt)
{
    memset(in, 0, sizeof *in); in->sensor_ok = true; in->dt_s = dt; in->duty_rail = 1.0f;
}
static void feed(thermal_guard_input_t *in, float pid, bool probe, float hold, bool probe_ok)
{
    in->commanded_duty = probe ? 1.0f : pid;
#ifndef DEVBUILD
    in->g1_probe_ok = probe_ok; in->model_hold_duty = hold;
#ifndef R5BUILD
    in->g1_pid_duty = probe ? (pid > 0.001f ? pid : 0.001f) : 0.0f; /* round 6 field; R5BUILD = the tree before round 6 */
#endif
#else
    (void)hold; (void)probe_ok;
#endif
}
#ifdef DEVBUILD
static bool probing(const thermal_guard_state_t *s) { (void)s; return false; }
#define PROBE_STARTS 0
#else
static bool probing(const thermal_guard_state_t *s) { return s->g1_probe; }
#define PROBE_STARTS g1_probe_starts
#endif

static void fire(int id)
{
    /* the plant: T' = R * (u - h x) / (1 - 0.6 h) in C/min, x = (T-20)/(top-20): Rtop (0.22..0.6) is the climb at full power at the top, x = 1 */
    const double top = rr(900, 1250), Rtop = rr(0.22, 0.6), h = rr(0.5, 0.9), R = Rtop * (1 - 0.6 * h) / (1 - h), ratio = rr(0.85, 1.1), rp = rr(0.3, 1.0) * Rtop;
    const double kp = rr(0.01, 0.03), ki = rr(0.0, 0.00002), lag = rr(0, 300);
    const bool slow_ok = rnd() < 0.5;
    const float win = (float)rr(300, 900), sanity = (float)rr(0.3, 1.0);
    const float dt = 10.0f;
    thermal_guard_cfg_t c; cfg_init(&c, win, sanity);
    thermal_guard_state_t s; memset(&s, 0, sizeof s); thermal_guard_reset(&s);
    thermal_guard_input_t in; in_init(&in, dt);
    double x0 = rr(0.2, 0.5), T = 20 + x0 * (top - 20), Tm = T, I = 0, t = 0, hold_t = 0; int trip = -1; /* established firing: starts at 20..50 percent of the range, setpoint on the reading */
#ifndef DEVBUILD
    g1_probe_starts = 0;
#endif
    for (long i = 1; i < 60000 && trip < 0; i++) {
        t = i * dt;
        double sp = (20 + x0 * (top - 20)) + rp * (t > 1800 ? t - 1800 : 0) / 60.0; /* 30 minutes settled first */ if (sp > top) { sp = top; if (Tm > top - 8 || hold_t > 0) hold_t += dt; }
        if (hold_t > 7200) break;
        double x = (T - 20) / (top - 20); if (x < 0) x = 0;
        double e = sp - Tm, xsp = (sp - 20) / (top - 20);
        double ff = ratio * h * xsp;
        I += ki * e * dt; if (I > 0.5) I = 0.5; if (I < -0.5) I = -0.5;
        double pid = ff + kp * e + I; if (pid < 0) pid = 0; if (pid > 1) pid = 1;
        bool pr = probing(&s);
        in.setpoint_c = (float)sp; in.measurement_c = (float)(Tm + ((i & 1) ? 0.1 : -0.1)); in.slow_climb_ok = slow_ok;
        feed(&in, (float)pid, pr, (float)ff, true);
        if (thermal_guard_tick(&s, &c, &in)) { trip = (int)t; break; }
        double u = pr ? 1.0 : pid;
        if (getenv("G1Q_TRACE") && id == atoi(getenv("G1Q_TRACE")) && i % 12 == 0) fprintf(stderr, "t %.0f T %.1f sp %.1f pid %.2f probe %d\n", t, Tm, sp, pid, (int)pr);
        double dT = R * (u - h * x) / (1 - 0.6 * h) * dt / 60.0;
        T += dT; if (lag > 0) Tm += (T - Tm) * dt / lag; else Tm = T;
    }
    if (getenv("G1Q_DBG") && trip >= 0) fprintf(stderr, "F %d reason %d %s\n", id, (int)s.reason, s.detail);
    printf("F %d %d %d\n", id, trip, (int)PROBE_STARTS);
}

/* a stuck reading: the plant is dead to the guard (reading flat, noisy); the duty ramps to the rail */
static void stuck_case(const char *tag, int id, float gap, float d0, float slope, float hold, float win, float rail, float sanity, bool slow_ok, int cut_after, float dt)
{
    thermal_guard_cfg_t c; cfg_init(&c, win, sanity);
    thermal_guard_state_t s; memset(&s, 0, sizeof s); thermal_guard_reset(&s);
    thermal_guard_input_t in; in_init(&in, dt); in.duty_rail = rail; in.setpoint_c = 700.0f + gap; in.slow_climb_ok = slow_ok;
#ifndef DEVBUILD
    g1_probe_starts = 0;
#endif
    int trip = -1, since = -1; bool cut_done = false;
    for (long i = 1; i < 30000 && trip < 0; i++) {
        double t = i * dt;
        float d = d0 + slope * (float)t; if (d > rail) d = rail; if (d > 1.0f) d = 1.0f;
        bool pr = probing(&s);
        if (pr && since < 0) since = 0; else if (pr) since += (int)dt; else since = -1;
        bool pok = true;
        if (cut_after > 0 && pr && !cut_done && since >= cut_after) { pok = false; cut_done = true; }
        in.measurement_c = 700.0f + ((i & 1) ? 0.15f : -0.15f);
        feed(&in, d, pr, hold, pok);
        if (thermal_guard_tick(&s, &c, &in)) { trip = (int)t; break; }
    }
    if (getenv("G1Q_DBG") && trip >= 0) fprintf(stderr, "%s %d reason %d %s\n", tag, id, (int)s.reason, s.detail);
    printf("%s %d %d %d\n", tag, id, trip, (int)PROBE_STARTS);
}

int main(int argc, char **argv)
{
    const char *m = argc > 1 ? argv[1] : "";
    int n = argc > 2 ? atoi(argv[2]) : 0; rs = argc > 3 ? strtoull(argv[3], 0, 10) : 1; for (int k = 0; k < 4; k++) rnd();
    if (!strcmp(m, "fire")) for (int i = 0; i < n; i++) fire(i);
    else if (!strcmp(m, "stuck") || !strcmp(m, "cut")) {
        const bool cut = !strcmp(m, "cut");
        for (int i = 0; i < n; i++) {
            float gap = (float)rr(15, 40), d0 = (float)rr(0.25, 0.9), slope = (float)(rnd() < 0.3 ? 0 : rr(0, 0.0012)), hold = (float)(rnd() < 0.15 ? 0 : rr(0.1, 0.6));
            float win = (float)rr(300, 900), rail = rnd() < 0.7 ? 1.0f : (float)rr(0.6, 0.95), sanity = (float)rr(0.3, 1.0); bool slow = rnd() < 0.5; float dt = rnd() < 0.5 ? 1.0f : 5.0f;
            int ca = cut ? 1 + (int)(rnd() * 400) : 0;
            if (getenv("G1Q_PARAMS") && i == atoi(getenv("G1Q_PARAMS"))) fprintf(stderr, "case %d gap %.2f d0 %.3f slope %.6f hold %.3f win %.0f rail %.3f sanity %.3f slow %d dt %.0f cut %d\n", i, gap, d0, slope, hold, win, rail, sanity, (int)slow, dt, ca);
            stuck_case(cut ? "C" : "S", i, gap, d0, slope, hold, win, rail, sanity, slow, ca, dt);
        }
    } else if (!strcmp(m, "grid")) {
        int id = 0;
        for (float d0 = 0.30f; d0 <= 0.86f; d0 += 0.01f) for (float sl = 0; sl <= 0.0012f; sl += 0.00002f)
            stuck_case("G", id++, 25.0f, d0, sl, 0.35f, 900, 1.0f, 0.5f, false, 0, 1.0f);
    }
    fprintf(stderr, "sizeof state %u input %u\n", (unsigned)sizeof(thermal_guard_state_t), (unsigned)sizeof(thermal_guard_input_t));
    return 0;
}
