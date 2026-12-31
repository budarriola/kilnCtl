#include "scenario.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

scenario_t g_sc;

/* ---- tiny JSON reader (objects, arrays, strings, numbers, true/false/null) ---- */
typedef struct jnode { char type; double num; char *str; struct jnode *kids; struct jnode *next; char *key; } jnode;
static const char *p;
static void ws(void) { while (*p && isspace((unsigned char)*p)) p++; }
static jnode *parse(void);
static char *pstr(void)
{
    char buf[512]; size_t n = 0;
    p++;
    while (*p && *p != '"' && n < sizeof(buf) - 1) {
        if (*p == '\\' && p[1]) { p++; buf[n++] = (*p == 'n') ? '\n' : *p; p++; }
        else buf[n++] = *p++;
    }
    if (*p == '"') p++;
    buf[n] = 0;
    return _strdup(buf);
}
static jnode *parse(void)
{
    ws();
    jnode *n = calloc(1, sizeof(*n));
    if (*p == '{' || *p == '[') {
        char close = (*p == '{') ? '}' : ']';
        n->type = (*p == '{') ? 'o' : 'a';
        p++;
        jnode **tail = &n->kids;
        for (;;) {
            ws();
            if (*p == close) { p++; break; }
            if (!*p) break;
            char *key = NULL;
            if (n->type == 'o') { ws(); key = pstr(); ws(); if (*p == ':') p++; }
            jnode *k = parse();
            k->key = key;
            *tail = k; tail = &k->next;
            ws(); if (*p == ',') p++;
        }
    } else if (*p == '"') { n->type = 's'; n->str = pstr(); }
    else if (!strncmp(p, "true", 4)) { n->type = 'b'; n->num = 1; p += 4; }
    else if (!strncmp(p, "false", 5)) { n->type = 'b'; n->num = 0; p += 5; }
    else if (!strncmp(p, "null", 4)) { n->type = 'z'; p += 4; }
    else { char *e; n->type = 'n'; n->num = strtod(p, &e); if (e == p) { e = (char *)p + 1; } p = e; }
    return n;
}
static jnode *get(jnode *o, const char *key)
{
    if (!o || o->type != 'o') return NULL;
    for (jnode *k = o->kids; k; k = k->next) if (k->key && !strcmp(k->key, key)) return k;
    return NULL;
}
static jnode *at(jnode *a, int i) { if (!a || a->type != 'a') return NULL; jnode *k = a->kids; while (k && i--) k = k->next; return k; }
static double num(jnode *n, double d) { return (n && (n->type == 'n' || n->type == 'b')) ? n->num : d; }
static void str(jnode *n, char *out, size_t cap, const char *d)
{
    snprintf(out, cap, "%s", (n && n->type == 's') ? n->str : d);
}
static void jfree(jnode *n)
{
    while (n) { jnode *nx = n->next; jfree(n->kids); free(n->str); free(n->key); free(n); n = nx; }
}

static sc_state_t state_from(const char *s)
{
    static const char *names[] = {"idle", "heating", "holding", "paused", "held_back", "cooling", "finished", "finished_short", "fault", "autotune"};
    for (int i = 0; i < 10; i++) if (!strcmp(s, names[i])) return (sc_state_t)i;
    return SC_IDLE;
}

bool scenario_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)len + 1);
    if (!buf) { fclose(f); return false; }
    size_t got = fread(buf, 1, (size_t)len, f); buf[got] = 0; fclose(f);
    p = buf;
    jnode *root = parse();
    free(buf);
    if (!root || root->type != 'o') { jfree(root); return false; }
    double keep_speed = g_sc.speed > 0 ? g_sc.speed : 1.0; bool keep_f = g_sc.unit_f;
    memset(&g_sc, 0, sizeof(g_sc));
    g_sc.speed = keep_speed; g_sc.unit_f = keep_f;
    str(get(root, "name"), g_sc.name, sizeof(g_sc.name), "scenario");
    g_sc.setup_complete = num(get(root, "setup_complete"), 1) != 0;
    g_sc.zones = (int)num(get(root, "zones"), 3); if (g_sc.zones < 1) g_sc.zones = 1; if (g_sc.zones > 3) g_sc.zones = 3;
    static const char *dn[3] = {"Top", "Middle", "Bottom"};
    for (int i = 0; i < 3; i++) {
        str(at(get(root, "zone_names"), i), g_sc.zone_names[i], sizeof(g_sc.zone_names[i]), dn[i]);
        g_sc.tc_lost[i] = num(at(get(root, "thermocouple_lost"), i), 0) != 0;
    }
    jnode *sl = get(root, "safety_link");
    g_sc.safety_down = sl && sl->type == 's' && !strcmp(sl->str, "down");
    jnode *tr = get(root, "trip");
    if (tr && tr->type == 'o') {
        g_sc.has_trip = true;
        str(get(tr, "reason"), g_sc.trip_reason, sizeof(g_sc.trip_reason), "S1");
        str(get(tr, "text"), g_sc.trip_text, sizeof(g_sc.trip_text), "Safety trip");
        g_sc.trip_zone = (int)num(get(tr, "zone"), 0);
    }
    jnode *run = get(root, "run");
    char sbuf[24]; str(get(run, "state"), sbuf, sizeof(sbuf), "idle");
    g_sc.state = state_from(sbuf);
    str(get(run, "profile"), g_sc.profile, sizeof(g_sc.profile), "");
    g_sc.segment = (int)num(get(run, "segment"), 0); g_sc.segments = (int)num(get(run, "segments"), 0);
    jnode *sk = get(run, "segment_kind"); g_sc.seg_is_hold = sk && sk->type == 's' && !strcmp(sk->str, "hold");
    g_sc.setpoint_c = num(get(run, "setpoint_c"), 0); g_sc.final_c = num(get(run, "final_c"), 0);
    g_sc.elapsed0_s = num(get(run, "elapsed_s"), 0); g_sc.remaining0_s = num(get(run, "remaining_s"), 0);
    g_sc.held_back_zone = (int)num(get(run, "held_back_zone"), -1);
    jnode *hz = get(run, "held_back_zone"); if (!hz || hz->type != 'n') g_sc.held_back_zone = -1;
    { jnode *dfr = get(run, "deferred"); g_sc.deferred = dfr && dfr->type == 's'; } /* G4SAG-R2 */
    g_sc.weld_mask = (int)num(get(run, "weld_mask"), 0) & 7;
    g_sc.release_reason = (int)num(get(run, "release_reason"), 0); g_sc.release_mask = (int)num(get(run, "release_mask"), 1);
    { jnode *ar = get(run, "after_reboot"); g_sc.after_reboot = ar && ar->type == 'b' && ar->num != 0; }
    str(get(run, "finished_short_reason"), g_sc.short_reason, sizeof(g_sc.short_reason), "");
    jnode *cost = get(run, "cost"); g_sc.has_cost = cost && cost->type == 'n'; g_sc.cost = num(cost, 0);
    for (int i = 0; i < 3; i++) {
        jnode *t = at(get(root, "temps"), i);
        if (!t) t = at(get(root, "temps"), 0);
        g_sc.temps[i] = (sc_temp_t){num(get(t, "start_c"), 20), num(get(t, "rate_c_per_min"), 0), num(get(t, "min_c"), 20),
                                    num(get(t, "max_c"), 1300), num(get(t, "wobble_c"), 0), num(get(t, "duty"), 0), num(get(t, "current_a"), 0)};
    }
    jnode *cl = get(root, "cooling");
    if (cl && cl->type == 'o') { g_sc.has_cooling = true; g_sc.cool_rate = num(get(cl, "rate_c_per_min"), -1); g_sc.safe_open_c = num(get(cl, "safe_open_c"), 100); }
    jnode *au = get(root, "autotune");
    if (au && au->type == 'o') {
        g_sc.has_autotune = true;
        str(get(au, "phase"), g_sc.at_phase, sizeof(g_sc.at_phase), "warming_up");
        g_sc.at_progress = num(get(au, "progress"), 0);
        str(get(au, "text"), g_sc.at_text, sizeof(g_sc.at_text), "");
    }
    jnode *el = get(root, "elements");
    if (el && el->type == 'o') {
        g_sc.has_elements = true;
        str(get(el, "state"), g_sc.el_state, sizeof(g_sc.el_state), "none");
        g_sc.el_zone = (int)num(get(el, "zone"), 0); g_sc.el_percent = (int)num(get(el, "percent"), 0);
        g_sc.el_counted = (int)num(get(el, "counted"), 0); g_sc.el_needed = (int)num(get(el, "needed"), 0); g_sc.el_stage = (int)num(get(el, "stage"), 0);
        g_sc.el_zones = (int)num(get(el, "zones"), 0); /* bit mask as the kiln sends it; 0 = the one zone */
        str(get(el, "last_use"), g_sc.el_use, sizeof(g_sc.el_use), "used");
    }
    jnode *up = get(root, "update");
    g_sc.update_available = num(get(up, "available"), 0) != 0;
    str(get(up, "version"), g_sc.update_version, sizeof(g_sc.update_version), "");
    jfree(root);
    g_sc.t = 0; g_sc.t_state = 0;
    return true;
}

void scenario_advance_ms(double real_ms) { g_sc.t += real_ms * g_sc.speed / 1000.0; }

double scenario_temp_c(int zone, bool *valid)
{
    if (zone < 0 || zone > 2) { if (valid) *valid = false; return 0; }
    if (valid) *valid = !g_sc.tc_lost[zone] && zone < g_sc.zones;
    const sc_temp_t *c = &g_sc.temps[zone];
    double v = c->start_c + c->rate_c_per_min * g_sc.t / 60.0;
    if (v < c->min_c) v = c->min_c;
    if (v > c->max_c) v = c->max_c;
    return v + c->wobble_c * sin(g_sc.t / 37.0 + zone);
}

bool scenario_running(void)
{
    return g_sc.state == SC_HEATING || g_sc.state == SC_HOLDING || g_sc.state == SC_HELD_BACK || g_sc.state == SC_AUTOTUNE;
}
double scenario_elapsed_s(void) { return g_sc.elapsed0_s + (scenario_running() ? g_sc.t - g_sc.t_state : 0); }
double scenario_remaining_s(void)
{
    double r = g_sc.remaining0_s - (scenario_running() ? g_sc.t - g_sc.t_state : 0);
    return r < 0 ? 0 : r;
}
void scenario_set_state(sc_state_t s)
{
    g_sc.elapsed0_s = scenario_elapsed_s();
    g_sc.remaining0_s = scenario_remaining_s();
    g_sc.t_state = g_sc.t;
    g_sc.state = s;
}
