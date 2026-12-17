// WP7a tests (docs/WITNESS_CONE_PLAN.md sec 7, decisions 46, 49, 52, 55, 56, 62): the executor-side witness record
// (witness_record.c). One test per caller duty the witness_cone.c core expects (the WP3 reading, mirrored by sim_witness.c).
#include "test_common.h"
#include "../drivers/control/cone_table.h"
#include "../drivers/control/heatwork_estimator.h"
#include "../drivers/control/witness_cone.h"
#include "../drivers/control/witness_record.h"

#include <math.h>
#include <string.h>

static int ridx(const char *label)
{
    for (int i = 0; i < cone_table_count(); i++)
        if (strcmp(cone_table_get(i)->cone_label, label) == 0) return i;
    return -1;
}

// A cone fit whose F at offset x equals f_th (the cone-test recipe): F(x) = f*exp(-(E/R)*(1/(te-x) - 1/te)).
static witness_cone_fit_t rfit_at(int cone, double te_k, double x, double f_th)
{
    const double e = HEATWORK_KINETICS[cone].e_j_mol;
    const double g = exp(-(e / HEATWORK_R_J_MOL_K) * (1.0 / (te_k - x) - 1.0 / te_k));
    witness_cone_fit_t o = {cone, f_th / g, 0.0};
    o.s = e * o.f / (HEATWORK_R_J_MOL_K * te_k * te_k);
    return o;
}

static witness_cone_fit_t rfit_none(int cone)
{
    witness_cone_fit_t o = {cone, 0.0, 0.0};
    return o;
}

static const witness_state_t GDU[3] = {WITNESS_DOWN, WITNESS_HALF, WITNESS_UPRIGHT}; // guide down, firing half, guard upright
static const witness_state_t UUU[3] = {WITNESS_UPRIGHT, WITNESS_UPRIGHT, WITNESS_UPRIGHT};

// origin peak: 10 min hold at 1222 C
static void wset_origin(witness_record_t *r)
{
    witness_rec_set_origin_peak(r, 10, 1222.0f);
}

static void fresh(witness_record_t *r, uint8_t placed_mask)
{
    const double lz0[WITNESS_REC_ZONES] = {0.0, 0.0, 0.0, 0.0};
    witness_rec_reset(r, false, 0);
    wset_origin(r);
    witness_rec_setup(r, 2, 10, 1222.0f, true, placed_mask, lz0);
}

// One accepted look of `zone` with the widened interval ending at (lo, hi): guide down at x_g, guard upright at x_u.
static void look(witness_record_t *r, int zone, double xg, double xu, witness_inference_t *o, double *tgt)
{
    const int c5 = ridx("5"), c6 = ridx("6"), c7 = ridx("7");
    witness_cone_fit_t f[3] = {rfit_at(c5, 1500.0, xg, 1.0), rfit_none(c6), rfit_at(c7, 1500.0, xu, 0.5)};
    uint32_t tok = 0;
    witness_rec_infer(r, zone, f, GDU, 0.0, o, &tok);
    double t = NAN;
    if (!witness_rec_commit(r, zone, o, tok, &t, NULL)) t = NAN;
    if (tgt) *tgt = t;
}

static void test_hot_start(void)
{
    witness_record_t r;
    witness_rec_reset(&r, false, 0);
    TEST_CHECK(!r.hot_start && r.witness_seg == WITNESS_REC_SEG_NONE && !r.setup, "reset: cold, no witness segment, no setup");
    const float cold[WITNESS_REC_ZONES] = {25.0f, 399.0f, NAN, NAN}, hot[WITNESS_REC_ZONES] = {NAN, NAN, 401.0f, NAN};
    TEST_CHECK(!witness_rec_hot_start_update(&r, false, false, false, cold), "hot start: cold first readings stay cold");
    TEST_CHECK(witness_rec_hot_start_update(&r, false, false, false, hot), "hot start: a late first reading above 400 C upgrades it");
    TEST_CHECK(witness_rec_hot_start_update(&r, false, false, false, cold), "hot start only ever upgrades false -> true");
    witness_rec_reset(&r, false, 0);
    TEST_CHECK(witness_rec_hot_start_update(&r, true, false, false, NULL), "hot start at run start: warm_started alone");
    witness_rec_reset(&r, false, 0);
    TEST_CHECK(witness_rec_hot_start_update(&r, false, false, true, NULL), "hot start at run start: previous firing unfinished alone");
    // The first reading of a zone is kept: a later cold reading does not erase a hot one, a later hot reading of a cold zone is not "first".
    witness_rec_reset(&r, false, 0);
    const float c1[WITNESS_REC_ZONES] = {100.0f, NAN, NAN, NAN}, c2[WITNESS_REC_ZONES] = {500.0f, NAN, NAN, NAN};
    (void)witness_rec_hot_start_update(&r, false, false, false, c1);
    TEST_CHECK(!witness_rec_hot_start_update(&r, false, false, false, c2) && r.first_reading_c[0] == 100.0f,
               "hot start: only a zone's FIRST valid reading counts");
}

static void test_intervals_feed_infer(void)
{
    witness_record_t r;
    fresh(&r, 0x01);
    witness_inference_t o;
    look(&r, 0, 9.0, 4.0, &o, NULL); // interval [2.5, 10.5]
    TEST_CHECK(o.status == WITNESS_INF_OK && fabs(o.dt_lo - 2.5) < 1e-6 && fabs(o.dt_hi - 10.5) < 1e-6 && r.z[0].nint == 1,
               "intervals: the first look records its widened interval");
    look(&r, 0, 14.0, 5.0, &o, NULL); // [3.5, 15.5]: intersects with the recorded [2.5, 10.5]
    TEST_CHECK(o.status == WITNESS_INF_OK && fabs(o.dt_lo - 3.5) < 1e-6 && fabs(o.dt_hi - 10.5) < 1e-6 && r.z[0].nint == 2,
               "intervals: the second look is inferred over the recorded first (decision 46): [3.5, 10.5]");
    TEST_CHECK(fabs(r.z[0].dt_use - 7.0) < 1e-6, "intervals: the offset in use is the intersection midpoint");
    // A refused / uncommitted inference commits nothing.
    const int c5 = ridx("5"), c6 = ridx("6"), c7 = ridx("7");
    witness_cone_fit_t f[3] = {rfit_at(c5, 1500.0, 20.0, 1.0), rfit_none(c6), rfit_at(c7, 1500.0, 15.0, 0.5)};
    const uint8_t n_before = r.z[0].nint;
    witness_rec_infer(&r, 0, f, GDU, 0.0, &o, NULL);
    TEST_CHECK(r.z[0].nint == n_before && fabs(r.z[0].dt_use - 7.0) < 1e-6, "intervals: infer alone mutates nothing (a refused look commits nothing)");
}

static void test_look_again_not_recorded(void)
{
    witness_record_t r;
    fresh(&r, 0x01);
    witness_inference_t o;
    look(&r, 0, 9.0, 4.0, &o, NULL);
    const int c5 = ridx("5"), c6 = ridx("6"), c7 = ridx("7");
    witness_cone_fit_t f[3] = {rfit_at(c5, 1500.0, 3.0, 0.5), rfit_none(c6), rfit_at(c7, 1500.0, 3.0, 0.5)};
    witness_rec_infer(&r, 0, f, UUU, 0.0, &o, NULL);
    TEST_CHECK(o.look_again, "look-again: an all-Upright observation is look_again");
    const double cap_before = r.z[0].cap;
    const uint8_t n_before = r.z[0].nint;
    double tgt = 1.0;
    uint32_t tok = 0;
    witness_rec_infer(&r, 0, f, UUU, 0.0, &o, &tok);
    TEST_CHECK(witness_rec_commit(&r, 0, &o, tok, &tgt, NULL) && isnan(tgt), "look-again: the learning target is NaN (learn_step changes nothing)");
    TEST_CHECK(r.z[0].nint == n_before, "look-again: its interval is not recorded");
    TEST_CHECK(r.z[0].has_cap && r.z[0].cap == cap_before, "look-again: keeps the earlier cap");
}

static void test_replaced_prev_restart(void)
{
    witness_record_t r;
    fresh(&r, 0x01);
    witness_inference_t o;
    double tgt = 0.0;
    look(&r, 0, 9.0, 4.0, &o, &tgt); // misread [2.5, 10.5]
    TEST_CHECK(!o.replaced_prev && fabs(tgt - 6.5) < 1e-6 && r.z[0].nint == 1, "replaced_prev: the first look alone, learning target 6.5");
    look(&r, 0, 30.0, 25.0, &o, &tgt); // true [23.5, 31.5]: disjoint -> replaces
    TEST_CHECK(o.status == WITNESS_INF_OK && o.replaced_prev, "replaced_prev: the contradicting look replaces the earlier ones (decision 55)");
    TEST_CHECK(r.z[0].nint == 1 && r.z[0].nrepl == 1, "replaced_prev: the recorded intervals restart from the replacing look");
    TEST_CHECK(fabs(r.z[0].lo[0] - 23.5) < 1e-6 && fabs(r.z[0].hi[0] - 31.5) < 1e-6, "replaced_prev: the one recorded interval is the replacing one");
    TEST_CHECK(fabs(tgt - 27.5) < 1e-6, "replaced_prev: the learning list restarts, so the target is the replacing look's midpoint, not a mix");
    look(&r, 0, 33.0, 26.0, &o, &tgt); // [24.5, 34.5]: intersects the replacing look only
    TEST_CHECK(!o.replaced_prev && fabs(o.dt_lo - 24.5) < 1e-6 && fabs(o.dt_hi - 31.5) < 1e-6 && r.z[0].nint == 2,
               "replaced_prev: a consistent later look intersects with the replacing one only");
}

static void test_dt_cap_every_zone(void)
{
    witness_record_t r;
    fresh(&r, 0x07);
    witness_inference_t o0, o1;
    witness_zone_in_t zi[3];
    memset(zi, 0, sizeof zi);
    look(&r, 0, 9.0, 4.0, &o0, NULL);
    look(&r, 1, 14.0, 6.0, &o1, NULL);
    for (int z = 0; z < 3; z++) witness_rec_zone_input(&r, z, false, NULL, 0, 0.0, &zi[z]);
    TEST_CHECK(zi[0].has_dt_cap && fabs(zi[0].dt_cap - o0.dt_cap) < 1e-9, "dt_cap: observed zone 0 carries has_dt_cap and its cap");
    TEST_CHECK(zi[1].has_dt_cap && fabs(zi[1].dt_cap - o1.dt_cap) < 1e-9, "dt_cap: observed zone 1 carries has_dt_cap and its OWN cap");
    TEST_CHECK(!zi[2].has_dt_cap && !zi[2].observed, "dt_cap: a never-observed zone has no cap (zero-initialised: off)");
    // This request's solve sees the new look's cap before the commit (decision 52); the zone not in the request keeps its recorded one.
    witness_inference_t pend;
    const int c5 = ridx("5"), c6 = ridx("6"), c7 = ridx("7");
    witness_cone_fit_t f[3] = {rfit_at(c5, 1500.0, 20.0, 1.0), rfit_none(c6), rfit_at(c7, 1500.0, 14.0, 0.5)};
    witness_rec_infer(&r, 2, f, GDU, 0.0, &pend, NULL);
    witness_rec_zone_input(&r, 2, true, &pend, 0, 0.0, &zi[2]);
    TEST_CHECK(zi[2].has_dt_cap && fabs(zi[2].dt_cap - pend.dt_cap) < 1e-9 && zi[2].observed && fabs(zi[2].dt_in_use - pend.dt_new) < 1e-9,
               "dt_cap: a requested, not yet committed zone gets the pending look's cap and offset");
    TEST_CHECK(!r.z[2].has_cap, "dt_cap: ... without committing it");
    // A later look-again keeps the earlier cap.
    witness_cone_fit_t g[3] = {rfit_at(c5, 1500.0, 3.0, 0.5), rfit_none(c6), rfit_at(c7, 1500.0, 3.0, 0.5)};
    witness_inference_t la;
    witness_rec_infer(&r, 0, g, UUU, 0.0, &la, NULL);
    witness_rec_zone_input(&r, 0, true, &la, 0, 0.0, &zi[0]);
    TEST_CHECK(zi[0].has_dt_cap && fabs(zi[0].dt_cap - o0.dt_cap) < 1e-9 && zi[0].observed, "dt_cap: a look-again request keeps the earlier cap (and the zone stays observed)");
    // A look-again alone does not make a zone observed (decision 47).
    memset(&zi[2], 0, sizeof zi[2]);
    fresh(&r, 0x04);
    witness_rec_infer(&r, 2, g, UUU, 0.0, &la, NULL);
    witness_rec_zone_input(&r, 2, true, &la, 0, 0.0, &zi[2]);
    TEST_CHECK(!zi[2].observed && !zi[2].has_dt_cap, "dt_cap: an all-Upright-only request is neither observed nor capped");
}

static void test_has_learned(void)
{
    witness_record_t r;
    fresh(&r, 0x03);
    witness_zone_in_t z;
    memset(&z, 0, sizeof z);
    witness_rec_zone_input(&r, 0, false, NULL, 0, 0.0, &z);
    TEST_CHECK(!z.has_learned, "has_learned: n_z == 0 (never learned): off");
    witness_rec_zone_input(&r, 0, false, NULL, 1, 0.0, &z);
    TEST_CHECK(z.has_learned && z.l_z == 0.0, "has_learned: n_z > 0 sets it even for a learned offset of exactly 0 (L2)");
    witness_rec_zone_input(&r, 1, false, NULL, 3, 14.3, &z);
    TEST_CHECK(z.has_learned && fabs(z.l_z - 14.3) < 1e-12, "has_learned: the learned offset is passed through");
}

// ---- solver fixture: 60 C/hr from 20 C to 1222 C, end of the ramp, firing cone 6 / guard 7 (the cone-test fixture) ----
static void ramp_state(heatwork_state_t *s, double dt_c)
{
    heatwork_reset(s);
    for (long k = 0; 20.0 + (double)k / 60.0 < 1222.0; k++) heatwork_accumulate(s, (float)(20.0 + (double)k / 60.0 - dt_c), true, 1.0f, true);
}

typedef struct {
    int c6, c7;
    heatwork_state_t b0;
    witness_seg_t seg[1];
    witness_fc_in_t fc;
} rfix_t;

static void rfix_init(rfix_t *x)
{
    x->c6 = ridx("6");
    x->c7 = ridx("7");
    ramp_state(&x->b0, 0.0);
    x->seg[0] = (witness_seg_t){1222.0f, 60.0f, 10.0f};
    x->fc = (witness_fc_in_t){.seg = x->seg, .n = 1, .start_c = 1222.0f, .peak_idx = 0, .dwelling_peak = true, .peak_hold_min = 10.0f};
}

static witness_zone_in_t rzone(const rfix_t *x, int zone)
{
    witness_zone_in_t z;
    memset(&z, 0, sizeof z);
    z.zone = zone;
    z.has_set = true;
    z.relay_driving = true;
    z.zone_ok = true;
    z.f_fire = x->b0.f[x->c6];
    z.s_fire = x->b0.s[x->c6];
    z.f_guard = x->b0.f[x->c7];
    z.s_guard = x->b0.s[x->c7];
    z.fc = &x->fc;
    return z;
}

static witness_solve_in_t rsolve(const rfix_t *x, const witness_zone_in_t *z, int n, int old)
{
    witness_solve_in_t s;
    memset(&s, 0, sizeof s);
    s.zones = z;
    s.n_zones = n;
    s.fire_cone = x->c6;
    s.guard_cone = x->c7;
    s.dwell_min_old = old;
    s.headroom_min = 120;
    s.dwelling = true;
    return s;
}

static void test_scheduled_dwell_and_headroom(void)
{
    witness_record_t r;
    fresh(&r, 0x03); // witness_seg 2, scheduled 10
    witness_solve_in_t s;
    memset(&s, 0, sizeof s);
    witness_rec_solve_fill(&r, &s);
    TEST_CHECK(s.scheduled_dwell_min == 10 && s.witness_seg == 2 && s.headroom_min == WITNESS_FIRING_ADD_MAX_MIN && !s.learned_start,
               "solve fill: scheduled hold, witness_seg, headroom from WITNESS_FIRING_ADD_MAX_MIN, no learned start without a taken token");
    witness_rec_note_added(&r, 45);
    witness_rec_note_added(&r, -5);
    witness_rec_note_added(&r, 0);
    witness_rec_solve_fill(&r, &s);
    TEST_CHECK(s.headroom_min == WITNESS_FIRING_ADD_MAX_MIN - 45 && !s.learned_start, "headroom: spends only positive added minutes");
    witness_rec_note_added(&r, 200);
    witness_rec_solve_fill(&r, &s);
    TEST_CHECK(s.headroom_min == 0, "headroom: never negative");
    witness_rec_reset(&r, false, 0);
    witness_rec_solve_fill(&r, &s);
    TEST_CHECK(s.scheduled_dwell_min == 0 && s.witness_seg == -1 && s.headroom_min == WITNESS_FIRING_ADD_MAX_MIN,
               "reset: no scheduled hold, no witness segment, full headroom");

    // Decision 49 through the real solve: 10 scheduled + 30 added = 40; a tight guard cap (a setless zone whose guard reads 40 C ahead)
    // withdraws the added minutes back to the cap. The record supplies the scheduled hold; unset (a reset record) never withdraws.
    static rfix_t x;
    rfix_init(&x);
    heatwork_state_t ah;
    ramp_state(&ah, -40.0);
    witness_zone_in_t z[2];
    z[0] = rzone(&x, 0);
    z[0].observed = true;
    z[0].dt_in_use = 25.0;
    z[1] = rzone(&x, 1);
    z[1].has_set = false;
    z[1].f_guard = ah.f[x.c7];
    z[1].s_guard = ah.s[x.c7];
    fresh(&r, 0x01); // scheduled 10
    witness_solve_in_t ss = rsolve(&x, z, 2, 40);
    witness_rec_solve_fill(&r, &ss);
    ss.headroom_min = 0;
    witness_hold_out_t ho;
    witness_hold_solve(&ss, &ho);
    TEST_CHECK(ho.ok && ho.changed && ho.action == WITNESS_ACT_SHORTEN && ho.new_dwell_min < 40 && ho.new_dwell_min >= 10,
               "scheduled_dwell_min (49): the record's scheduled hold lets the solve withdraw witness-added minutes over the cap");
    witness_record_t blank;
    witness_rec_reset(&blank, false, 0);
    ss = rsolve(&x, z, 2, 40);
    witness_rec_solve_fill(&blank, &ss);
    witness_hold_solve(&ss, &ho);
    TEST_CHECK(ho.ok && !ho.changed && ho.new_dwell_min == 40, "scheduled_dwell_min (49): an unset scheduled hold never withdraws (fail closed)");
}

// WP7b: decision 49 / 68 (w0) at a 0 min scheduled hold: the record sets has_scheduled_dwell, so the withdrawal runs; without a setup it does not.
static void test_has_scheduled_dwell_zero_hold(void)
{
    witness_record_t r;
    const double lz0[WITNESS_REC_ZONES] = {0.0, 0.0, 0.0, 0.0};
    witness_rec_reset(&r, false, 0);
    witness_solve_in_t blank_in;
    memset(&blank_in, 0, sizeof blank_in);
    witness_rec_solve_fill(&r, &blank_in);
    TEST_CHECK(!blank_in.has_scheduled_dwell, "has_scheduled_dwell: false before setup");
    witness_rec_set_origin_peak(&r, 0, 1222.0f); // a firing with NO hold at the peak
    TEST_CHECK(witness_rec_setup(&r, 2, 40, 1222.0f, true, 0x01, lz0), "zero hold: setup (working copy already has 40 added min)");
    witness_solve_in_t ss;
    memset(&ss, 0, sizeof ss);
    witness_rec_solve_fill(&r, &ss);
    TEST_CHECK(ss.has_scheduled_dwell && ss.scheduled_dwell_min == 0, "has_scheduled_dwell: true after setup, scheduled hold 0");
    static rfix_t x;
    rfix_init(&x);
    heatwork_state_t ah;
    ramp_state(&ah, -40.0);
    witness_zone_in_t z[2];
    z[0] = rzone(&x, 0);
    z[0].observed = true;
    z[0].dt_in_use = 25.0;
    z[1] = rzone(&x, 1);
    z[1].has_set = false;
    z[1].f_guard = ah.f[x.c7];
    z[1].s_guard = ah.s[x.c7];
    ss = rsolve(&x, z, 2, 40);
    witness_rec_solve_fill(&r, &ss);
    ss.headroom_min = 0;
    witness_hold_out_t ho;
    witness_hold_solve(&ss, &ho);
    TEST_CHECK(ho.ok && ho.changed && ho.action == WITNESS_ACT_SHORTEN && ho.new_dwell_min < 40 && ho.new_dwell_min >= 0,
               "decision 49 at a 0 min hold: the record's has_scheduled_dwell lets the solve withdraw the added minutes");
    ss = rsolve(&x, z, 2, 40);
    ss.scheduled_dwell_min = 0; /* the same hold without the flag (what WP7a handed the solve) */
    ss.has_scheduled_dwell = false;
    ss.headroom_min = 0;
    witness_hold_solve(&ss, &ho);
    TEST_CHECK(ho.ok && !ho.changed && ho.new_dwell_min == 40, "control: without has_scheduled_dwell a 0 min hold never withdraws");
}

static void test_single_learned_start(void)
{
    witness_record_t r;
    fresh(&r, 0x01);
    TEST_CHECK(!witness_rec_take_learned_start(&r, false, false, 2), "learned start: no learned zone: not taken");
    TEST_CHECK(!witness_rec_take_learned_start(&r, true, true, 2), "learned start: already dwelling (a late look, not the segment start): not taken");
    TEST_CHECK(!witness_rec_take_learned_start(&r, true, false, 1), "learned start: before the peak segment: not taken");
    TEST_CHECK(!r.pre_done, "learned start: refusals do not consume the one solve");
    TEST_CHECK(witness_rec_take_learned_start(&r, true, false, 2), "learned start: taken once when the peak segment starts");
    TEST_CHECK(r.pre_done, "learned start: marked taken");
    TEST_CHECK(!witness_rec_take_learned_start(&r, true, false, 2), "learned start: NEVER a second time in the firing (repeated applies would keep adding)");
    witness_rec_setup(&r, 2, 10, 1222.0f, true, 0x01, (double[WITNESS_REC_ZONES]){0});
    TEST_CHECK(!witness_rec_take_learned_start(&r, true, false, 2), "learned start: a re-setup (Change sets) does not re-arm it");
    // hot start: no learned-start correction until anchored
    witness_rec_reset(&r, true, 0);
    wset_origin(&r);
    witness_rec_setup(&r, 2, 10, 1222.0f, true, 0x01, (double[WITNESS_REC_ZONES]){0});
    TEST_CHECK(!witness_rec_take_learned_start(&r, true, false, 2), "learned start: a hot start has no learned-start correction");
    // not before setup
    witness_rec_reset(&r, false, 0);
    TEST_CHECK(!witness_rec_take_learned_start(&r, true, false, 0), "learned start: not before witness setup");

    // Through the real solve: the taken solve corrects; the next one (learned_start false) has no driver and corrects nothing (decision 62).
    static rfix_t x;
    rfix_init(&x);
    witness_zone_in_t z[1];
    z[0] = rzone(&x, 0);
    z[0].has_learned = true;
    z[0].l_z = 14.3;
    fresh(&r, 0x01);
    const bool take1 = witness_rec_take_learned_start(&r, true, false, 2);
    const bool take2 = witness_rec_take_learned_start(&r, true, false, 2);
    witness_solve_in_t s = rsolve(&x, z, 1, 30);
    witness_rec_solve_fill(&r, &s);
    TEST_CHECK(s.learned_start == take1, "learned start (62): the token reaches exactly the first solve input");
    witness_hold_out_t ho;
    witness_hold_solve(&s, &ho);
    TEST_CHECK(take1 && ho.ok && ho.changed && ho.new_dwell_min < 30 && ho.note == WITNESS_NOTE_NONE, "learned start (62): the single learned-start solve adjusts the hold");
    s = rsolve(&x, z, 1, 30);
    witness_rec_solve_fill(&r, &s);
    witness_hold_solve(&s, &ho);
    TEST_CHECK(!take2 && ho.ok && !ho.changed && ho.note == WITNESS_NOTE_NO_DRIVER && ho.new_dwell_min == 30,
               "learned start (62): every later solve has learned_start false: no driver, nothing corrected");
}

static void test_setup_keeps_observations(void)
{
    witness_record_t r;
    const double lz0[WITNESS_REC_ZONES] = {5.0, 6.0, 7.0, 8.0};
    witness_rec_reset(&r, false, 0);
    wset_origin(&r);
    witness_rec_setup(&r, 2, 10, 1222.0f, true, 0x03, lz0);
    TEST_CHECK(r.z[0].placed && r.z[1].placed && !r.z[2].placed && r.z[0].lz0 == 5.0 && r.z[1].dt_use == 6.0, "setup: placed zones take lz0 and start at the learned offset");
    witness_inference_t o;
    look(&r, 0, 9.0, 4.0, &o, NULL);
    const uint16_t seq = r.seq;
    const double lz0b[WITNESS_REC_ZONES] = {50.0, 50.0, 50.0, 50.0};
    TEST_CHECK(!witness_rec_setup(&r, 3, 20, 1222.0f, true, 0x05, lz0b) && r.witness_seg == 2 && r.scheduled_dwell_min == 10 && r.z[1].placed,
               "re-setup: a different witness segment is refused and changes nothing (M1)");
    TEST_CHECK(witness_rec_setup(&r, 2, 99, 1222.0f, true, 0x05, lz0b), "re-setup: same segment accepted (Change sets: zone 0 stays, zone 1 leaves, zone 2 arrives)");
    TEST_CHECK(r.scheduled_dwell_min == 10 && r.added_min == 0, "re-setup: the scheduled hold and the added minutes stay frozen from the first setup (M1)");
    TEST_CHECK(r.z[0].observed && r.z[0].nint == 1 && r.z[0].lz0 == 5.0, "re-setup: a zone that stays keeps its observations and its lz0");
    TEST_CHECK(!r.z[1].placed && r.z[1].nint == 0 && r.z[1].dt_use == 0.0, "re-setup: a zone that left is cleared");
    TEST_CHECK(r.z[2].placed && r.z[2].lz0 == 50.0 && r.seq > seq, "re-setup: new zone takes lz0, bumped seq");
    witness_inference_t bad = o;
    TEST_CHECK(!witness_rec_commit(&r, 1, &bad, 0, NULL, NULL), "commit to a zone with no placed set does nothing");
    // L2: lz0 and the learned flag survive unplace / re-place within the firing
    r.z[0].l_updated = true;
    witness_rec_setup(&r, 2, 10, 1222.0f, true, 0x04, lz0b); // zone 0 leaves
    witness_rec_setup(&r, 2, 10, 1222.0f, true, 0x05, lz0b); // and returns
    TEST_CHECK(r.z[0].placed && r.z[0].lz0 == 5.0 && r.z[0].l_updated && !r.z[0].observed && r.z[0].dt_use == 5.0,
               "re-place: keeps lz0 and l_updated (L2), observations are gone");
}

static void test_headroom_seed_and_freeze(void)
{
    witness_record_t r;
    const double lz0[WITNESS_REC_ZONES] = {0};
    witness_rec_reset(&r, false, 0);
    wset_origin(&r);
    TEST_CHECK(witness_rec_setup(&r, 2, 100, 1222.0f, true, 0x01, lz0) && r.scheduled_dwell_min == 10 && r.added_min == 90 && witness_rec_headroom_min(&r) == WITNESS_FIRING_ADD_MAX_MIN - 90,
               "headroom seed (H2): the first setup seeds the added minutes from the working copy");
    witness_rec_reset(&r, false, 0);
    wset_origin(&r);
    TEST_CHECK(witness_rec_setup(&r, 2, 5, 1222.0f, true, 0x01, lz0) && r.added_min == 0, "headroom seed: never negative");
    witness_rec_reset(&r, false, 0);
    TEST_CHECK(!witness_rec_setup(&r, 2, 100, 1222.0f, true, 0x01, lz0) && !r.setup && r.setup_refusal == WITNESS_SETUP_NO_ORIGIN, "no captured origin hold: the first setup is refused (the caller cannot name the scheduled hold)");
    witness_rec_reset(&r, false, 0);
    wset_origin(&r);
    TEST_CHECK(!witness_rec_setup(&r, 2, 10, 1222.0f, false, 0x01, lz0) && r.setup_refusal == WITNESS_SETUP_PEAK_CHANGED && !r.setup,
               "M1: the working copy's segment at witness_seg is not the peak: refused (peak_changed)");
    TEST_CHECK(!witness_rec_setup(&r, 2, 10, 1300.0f, true, 0x01, lz0) && r.setup_refusal == WITNESS_SETUP_PEAK_CHANGED && !r.setup,
               "M1: the peak target no longer matches the captured origin peak target: refused (peak_changed)");
    TEST_CHECK(witness_rec_setup(&r, 4, 10, 1222.0f, true, 0x01, lz0) && r.scheduled_dwell_min == 10,
               "M1: the peak may sit at another INDEX than in the origin (a segment was inserted before it): the origin peak hold still applies");
}

static void test_learned_start_token(void)
{
    witness_record_t r;
    fresh(&r, 0x03);
    witness_solve_in_t s;
    memset(&s, 0, sizeof s);
    // M3: no zone may have been observed before the learned-start solve
    witness_inference_t o;
    look(&r, 0, 9.0, 4.0, &o, NULL);
    TEST_CHECK(!witness_rec_take_learned_start(&r, true, false, 2) && !r.pre_done, "learned start (62, M3): refused once a zone is observed, and not consumed");
    fresh(&r, 0x03);
    TEST_CHECK(witness_rec_take_learned_start(&r, true, false, 2), "learned start (62, M3): taken before any look");
    witness_rec_solve_fill(&r, &s);
    TEST_CHECK(s.learned_start, "learned start token: the first fill carries it");
    witness_rec_solve_fill(&r, &s);
    TEST_CHECK(!s.learned_start, "learned start token: one-shot, the next fill is false");
}

static void test_commit_staleness_and_status(void)
{
    witness_record_t r;
    fresh(&r, 0x03);
    const int c5 = ridx("5"), c6 = ridx("6"), c7 = ridx("7");
    witness_cone_fit_t f[3] = {rfit_at(c5, 1500.0, 9.0, 1.0), rfit_none(c6), rfit_at(c7, 1500.0, 4.0, 0.5)};
    witness_inference_t o, o2;
    uint32_t tok = 0, tok2 = 0;
    witness_rec_infer(&r, 0, f, GDU, 0.0, &o, &tok);
    witness_rec_infer(&r, 0, f, GDU, 0.0, &o2, &tok2);
    TEST_CHECK(o.status == WITNESS_INF_OK && tok == tok2, "token: two infers of an unchanged record agree");
    TEST_CHECK(witness_rec_commit(&r, 0, &o, tok, NULL, NULL) && r.z[0].nint == 1, "commit with the current token");
    TEST_CHECK(!witness_rec_commit(&r, 0, &o2, tok2, NULL, NULL) && r.z[0].nint == 1, "commit with a stale token (the zone changed since the infer): refused (M4)");
    witness_rec_infer(&r, 1, f, GDU, 0.0, &o, &tok);
    witness_rec_infer(&r, 0, f, GDU, 0.0, &o2, &tok2);
    TEST_CHECK(witness_rec_commit(&r, 1, &o, tok, NULL, NULL) && witness_rec_commit(&r, 0, &o2, tok2, NULL, NULL),
               "token: committing another zone does not invalidate a multi-zone request");
    witness_rec_infer(&r, 0, f, GDU, 0.0, &o, &tok);
    witness_rec_note_added(&r, 10);
    witness_rec_take_learned_start(&r, true, false, 2);
    uint32_t tok_after = 0;
    witness_inference_t o3;
    witness_rec_infer(&r, 0, f, GDU, 0.0, &o3, &tok_after);
    TEST_CHECK(tok == tok_after, "token: note_added and the learned-start take do not change it (gen is bumped only by setup)");
    witness_rec_setup(&r, 2, 10, 1222.0f, true, 0x03, (double[WITNESS_REC_ZONES]){0});
    TEST_CHECK(!witness_rec_commit(&r, 0, &o, tok, NULL, NULL), "token: a re-setup invalidates it");
    witness_record_t ra, rb, rc;
    witness_cone_fit_t f2[3] = {rfit_at(c5, 1500.0, 9.0, 1.0), rfit_none(c6), rfit_at(c7, 1500.0, 4.0, 0.5)};
    witness_inference_t oa, ob, oc;
    uint32_t ta = 0, tb = 0, tc = 0;
    witness_rec_reset(&ra, false, 7);
    wset_origin(&ra);
    witness_rec_setup(&ra, 2, 10, 1222.0f, true, 0x01, (double[WITNESS_REC_ZONES]){0});
    witness_rec_setup(&ra, 2, 10, 1222.0f, true, 0x01, (double[WITNESS_REC_ZONES]){0}); // run A's re-setup
    witness_rec_infer(&ra, 0, f2, GDU, 0.0, &oa, &ta);
    witness_rec_reset(&rb, false, 8); // run B (the executor adds 1 per run)
    wset_origin(&rb);
    witness_rec_setup(&rb, 2, 10, 1222.0f, true, 0x01, (double[WITNESS_REC_ZONES]){0});
    witness_rec_infer(&rb, 0, f2, GDU, 0.0, &ob, &tb);
    TEST_CHECK(ta != tb && (ta >> 24) == 7 && (tb >> 24) == 8, "token: run A's re-setup token never equals run B's first token (run id in the top byte)");
    TEST_CHECK(!witness_rec_commit(&rb, 0, &oa, ta, NULL, NULL) && witness_rec_commit(&rb, 0, &ob, tb, NULL, NULL), "token: another run's token is refused");
    witness_record_t rd;
    witness_inference_t od;
    uint32_t td = 0;
    witness_rec_reset(&rd, false, 9); // same setup history as run B, only the run id differs
    wset_origin(&rd);
    witness_rec_setup(&rd, 2, 10, 1222.0f, true, 0x01, (double[WITNESS_REC_ZONES]){0});
    witness_rec_infer(&rd, 0, f2, GDU, 0.0, &od, &td);
    witness_record_t re;
    witness_rec_reset(&re, false, 8); // run B's twin: same run id, same history, a fresh zone seq
    wset_origin(&re);
    witness_rec_setup(&re, 2, 10, 1222.0f, true, 0x01, (double[WITNESS_REC_ZONES]){0});
    TEST_CHECK(!witness_rec_commit(&re, 0, &od, td, NULL, NULL), "token: same gen and zone seq, other run id: refused by the run id alone");
    TEST_CHECK(witness_rec_commit(&rd, 0, &od, td, NULL, NULL), "token: control: the owning run's own token commits");
    witness_rec_reset(&rc, false, 0x91); // a boot with another seed
    wset_origin(&rc);
    witness_rec_setup(&rc, 2, 10, 1222.0f, true, 0x01, (double[WITNESS_REC_ZONES]){0});
    witness_rec_infer(&rc, 0, f2, GDU, 0.0, &oc, &tc);
    TEST_CHECK(tc != tb && tc != ta, "token: two boots with different seeds give different tokens");
    witness_rec_infer(&r, 0, f, GDU, 0.0, &o, &tok);
    const uint8_t n = r.z[0].nint;
    o.status = WITNESS_INF_BAD_INPUT;
    o.dt_lo = NAN;
    o.dt_hi = NAN;
    TEST_CHECK(!witness_rec_commit(&r, 0, &o, tok, NULL, NULL) && r.z[0].nint == n && !isnan(r.z[0].lo[0]), "commit of status != OK: refused, no NaN interval stored (M4)");
}

static void test_hot_start_frozen_after_setup(void)
{
    witness_record_t r;
    fresh(&r, 0x01);
    const float hot[WITNESS_REC_ZONES] = {NAN, NAN, 501.0f, NAN};
    TEST_CHECK(!witness_rec_hot_start_update(&r, true, true, true, hot), "hot start (L3): no upgrade after setup");
    witness_rec_reset(&r, false, 0);
    const float c[WITNESS_REC_ZONES] = {100.0f, NAN, NAN, NAN};
    (void)witness_rec_hot_start_update(&r, false, false, false, c);
    wset_origin(&r);
    witness_rec_setup(&r, 2, 10, 1222.0f, true, 0x01, (double[WITNESS_REC_ZONES]){0});
    witness_inference_t o;
    look(&r, 0, 9.0, 4.0, &o, NULL);
    TEST_CHECK(!witness_rec_hot_start_update(&r, true, false, false, NULL), "hot start (L3): no upgrade after an observation");
}

static void test_snapshot(void)
{
    witness_record_t r;
    fresh(&r, 0x03);
    witness_inference_t o;
    look(&r, 1, 9.0, 4.0, &o, NULL);
    witness_rec_note_added(&r, 30);
    witness_rec_snap_t sn;
    witness_rec_snapshot(&r, &sn);
    TEST_CHECK(sn.setup && sn.witness_seg == 2 && sn.scheduled_dwell_min == 10 && sn.added_min == 30 && sn.headroom_min == WITNESS_FIRING_ADD_MAX_MIN - 30, "snapshot: run fields");
    TEST_CHECK(sn.z[1].placed && sn.z[1].observed && sn.z[1].has_cap && sn.z[1].nint == 1 && !sn.z[0].observed && !sn.z[2].placed, "snapshot: per-zone fields");
}

// ---- WP7b ----
static void fresh_hot(witness_record_t *r, uint8_t placed_mask)
{
    const double lz0[WITNESS_REC_ZONES] = {0.0, 0.0, 0.0, 0.0};
    witness_rec_reset(r, true, 0);
    wset_origin(r);
    witness_rec_setup(r, 2, 10, 1222.0f, true, placed_mask, lz0);
}

static void test_anchor_commit(void)
{
    witness_record_t r;
    fresh_hot(&r, 0x03);
    TEST_CHECK(!r.z[1].anchored && r.z[1].tx_min == 0.0f, "anchoring: not anchored after setup");
    const uint32_t tok = witness_rec_zone_token(&r, 1);
    const uint16_t seq0 = r.seq;
    TEST_CHECK(witness_rec_commit_anchor(&r, 1, 34.0, 0.0, tok), "anchoring: an anchoring commit is accepted");
    TEST_CHECK(r.z[1].anchored && r.z[1].tx_min == 34.0f, "anchoring: anchored flag and t_x stored");
    TEST_CHECK(r.z[1].observed, "anchoring: the commit sets observed (the set now drives)");
    TEST_CHECK(r.seq == (uint16_t)(seq0 + 1), "anchoring: seq bumped");
    TEST_CHECK(!r.z[0].observed && !r.z[0].anchored, "anchoring: another zone is untouched");
    TEST_CHECK(!witness_rec_commit_anchor(&r, 1, 40.0, 0.0, witness_rec_zone_token(&r, 1)) && r.z[1].tx_min == 34.0f,
               "anchoring: an anchored zone is not re-anchored");
}

static void test_anchor_cold_and_dt(void)
{
    witness_record_t c;
    fresh(&c, 0x01); // cold start
    TEST_CHECK(!witness_rec_commit_anchor(&c, 0, 30.0, 0.0, witness_rec_zone_token(&c, 0)) && !c.z[0].anchored && !c.z[0].observed,
               "anchoring: refused when the run is not a hot start");
    witness_record_t r;
    fresh_hot(&r, 0x03);
    TEST_CHECK(!witness_rec_commit_anchor(&r, 0, 30.0, NAN, witness_rec_zone_token(&r, 0)), "anchoring: a NaN dT is refused");
    TEST_CHECK(witness_rec_commit_anchor(&r, 0, 30.0, 6.5, witness_rec_zone_token(&r, 0)), "anchoring: accepted with dT 6.5");
    TEST_CHECK(r.z[0].dt_use == 6.5 && r.z[0].has_cap && r.z[0].cap == 6.5, "anchoring: dT becomes dt_use and the zone's cap");
    witness_rec_snap_t sn;
    witness_rec_snapshot(&r, &sn);
    TEST_CHECK(sn.z[0].has_cap && sn.z[0].cap == 6.5f && sn.z[0].dt_use == 6.5f, "anchoring: cap and dt_use in the snapshot");
    witness_zone_in_t zi;
    memset(&zi, 0, sizeof zi);
    witness_rec_zone_input(&r, 0, false, NULL, 0, 0.0, &zi);
    TEST_CHECK(zi.observed && zi.has_dt_cap && zi.dt_cap == 6.5 && zi.dt_in_use == 6.5, "anchoring: the solve input carries observed, the cap and dt_in_use");
}

static void test_event_arg_dwell(void)
{
    TEST_CHECK(witness_rec_event_arg_dwell(95, 80) == (int32_t)((95u << 16) | 80u), "event arg: (new << 16) | old");
    TEST_CHECK(witness_rec_event_arg_dwell(95, 80) == 6226000, "event arg: the shared vector 95/80 is 6226000 (tools/PcTools decodes the same number)");
    TEST_CHECK(witness_rec_event_arg_dwell(-5, 70000) == (int32_t)((0u << 16) | 65535u), "event arg: clamped to 0..65535");
    TEST_CHECK(witness_rec_event_arg_dwell(1440, 0) == (int32_t)(1440u << 16), "event arg: a 24 h hold");
}

static void test_anchor_refusals(void)
{
    witness_record_t r;
    fresh_hot(&r, 0x01);
    const uint32_t t0 = witness_rec_zone_token(&r, 0);
    TEST_CHECK(!witness_rec_commit_anchor(&r, 2, 30.0, 0.0, witness_rec_zone_token(&r, 2)) && !r.z[2].anchored, "anchoring: a zone with no placed set is refused");
    TEST_CHECK(!witness_rec_commit_anchor(&r, 0, NAN, 0.0, t0) && !r.z[0].anchored, "anchoring: a NaN t_x is refused");
    TEST_CHECK(!witness_rec_commit_anchor(&r, 0, -1.0, 0.0, t0) && !r.z[0].anchored, "anchoring: a negative t_x is refused");
    TEST_CHECK(!witness_rec_commit_anchor(&r, 0, 30.0, 0.0, t0 + 1u) && !r.z[0].anchored && !r.z[0].observed, "anchoring: a stale token is refused");
    TEST_CHECK(!witness_rec_commit_anchor(&r, 9, 30.0, 0.0, 0), "anchoring: a bad zone is refused");
    // a re-setup that unplaces the zone drops the anchor; a later re-place starts unanchored
    TEST_CHECK(witness_rec_commit_anchor(&r, 0, 30.0, 0.0, t0), "anchoring: accepted with the fresh token");
    const double lz0[WITNESS_REC_ZONES] = {0, 0, 0, 0};
    TEST_CHECK(witness_rec_setup(&r, 2, 10, 1222.0f, true, 0x02, lz0) && !r.z[0].anchored && !r.z[0].observed,
               "anchoring: a zone that loses its set loses its anchor");
    TEST_CHECK(!witness_rec_commit_anchor(&r, 0, 30.0, 0.0, witness_rec_zone_token(&r, 0)), "anchoring: and cannot anchor while unplaced");
    // a re-setup that keeps the zone placed keeps the anchor (Change sets)
    witness_record_t q;
    fresh_hot(&q, 0x03);
    TEST_CHECK(witness_rec_commit_anchor(&q, 1, 20.0, 0.0, witness_rec_zone_token(&q, 1)), "anchoring: setup q");
    TEST_CHECK(witness_rec_setup(&q, 2, 10, 1222.0f, true, 0x03, lz0) && q.z[1].anchored && q.z[1].tx_min == 20.0f,
               "anchoring: a re-setup keeping the zone keeps its anchor");
}

static void test_anchor_infer_token(void)
{
    witness_record_t r;
    fresh_hot(&r, 0x03);
    witness_inference_t o;
    const int c5 = ridx("5"), c6 = ridx("6"), c7 = ridx("7");
    witness_cone_fit_t f[3] = {rfit_at(c5, 1500.0, 9.0, 1.0), rfit_none(c6), rfit_at(c7, 1500.0, 4.0, 0.5)};
    uint32_t tok = 0;
    witness_rec_infer(&r, 1, f, GDU, 0.0, &o, &tok);
    TEST_CHECK(tok == witness_rec_zone_token(&r, 1), "token: infer hands out the zone token");
    TEST_CHECK(witness_rec_commit_anchor(&r, 1, 12.0, 0.0, tok), "token: the anchoring commit takes the same token");
    TEST_CHECK(!witness_rec_commit(&r, 1, &o, tok, NULL, NULL), "token: the anchoring bumped the zone seq, so the older infer is stale");
}

static void test_pinned_zone(void)
{
    witness_record_t r;
    fresh(&r, 0x06);
    witness_rec_snap_t sn;
    witness_rec_snapshot(&r, &sn);
    TEST_CHECK(r.pinned_zone == -1 && sn.pinned_zone == -1, "pinned: none after reset");
    TEST_CHECK(witness_rec_set_pinned(&r, 2) && r.pinned_zone == 2, "pinned: a placed zone can be pinned");
    witness_rec_snapshot(&r, &sn);
    TEST_CHECK(sn.pinned_zone == 2, "pinned: in the snapshot");
    TEST_CHECK(!witness_rec_set_pinned(&r, 0) && r.pinned_zone == 2, "pinned: an unplaced zone is refused, the pin stays");
    TEST_CHECK(!witness_rec_set_pinned(&r, 7) && r.pinned_zone == 2, "pinned: a bad zone is refused");
    const double lz0[WITNESS_REC_ZONES] = {0, 0, 0, 0};
    witness_rec_setup(&r, 2, 10, 1222.0f, true, 0x02, lz0); // zone 2 loses its set
    TEST_CHECK(r.pinned_zone == -1, "pinned: a zone that loses its set no longer pins");
    TEST_CHECK(witness_rec_set_pinned(&r, 1) && witness_rec_set_pinned(&r, -1) && r.pinned_zone == -1, "pinned: -1 clears");
}

static void test_net_min_and_cone_set(void)
{
    witness_record_t r;
    fresh(&r, 0x03);
    witness_rec_note_net(&r, 10, 40);
    witness_rec_note_net(&r, 40, 25);
    TEST_CHECK(r.net_min == 15, "net_min: sums signed changes (+30 -15)");
    const uint16_t s = r.seq;
    witness_rec_note_net(&r, 25, 25);
    TEST_CHECK(r.net_min == 15 && r.seq == s, "net_min: no change leaves the record alone");
    witness_rec_note_net(&r, 100, 0);
    TEST_CHECK(r.net_min == -85, "net_min: can go negative");
    const int cones[3] = {ridx("5"), ridx("6"), ridx("7")};
    witness_rec_snap_t sn;
    witness_rec_snapshot(&r, &sn);
    TEST_CHECK(!sn.cones_frozen && sn.cone_set[0] == -1 && sn.net_min == -85, "cone set: not frozen before the call; net_min in the snapshot");
    const uint32_t big_gen = 0x12345678u;
    TEST_CHECK(witness_rec_freeze_cone_set(&r, cones, big_gen) == WITNESS_FREEZE_OK && r.cones_frozen && r.cone_gen == big_gen,
               "cone set: frozen with its (32-bit) generation");
    witness_rec_snapshot(&r, &sn);
    TEST_CHECK(sn.cones_frozen && sn.cone_set[1] == cones[1] && sn.cone_gen == big_gen, "cone set: in the snapshot, full 32-bit generation");
    // Change sets replaces the set: an infer token taken against the old set is stale, trims already applied are not the record's business
    witness_inference_t io;
    const int c5 = ridx("5"), c6 = ridx("6"), c7 = ridx("7");
    witness_cone_fit_t ft[3] = {rfit_at(c5, 1500.0, 9.0, 1.0), rfit_none(c6), rfit_at(c7, 1500.0, 4.0, 0.5)};
    uint32_t old_tok = 0;
    witness_rec_infer(&r, 1, ft, GDU, 0.0, &io, &old_tok);
    const int other[3] = {ridx("7"), ridx("8"), ridx("9")};
    const uint16_t seq_before = r.seq;
    TEST_CHECK(witness_rec_freeze_cone_set(&r, other, 8) == WITNESS_FREEZE_OK && r.cone_gen == 8 && r.cone_set[0] == other[0] && r.seq == (uint16_t)(seq_before + 1),
               "cone set: a re-freeze (Change sets) REPLACES the set and bumps seq");
    TEST_CHECK(!witness_rec_commit(&r, 1, &io, old_tok, NULL, NULL) && !r.z[1].observed, "cone set: an infer token from before the re-freeze is refused");
    uint32_t new_tok = 0;
    witness_rec_infer(&r, 1, ft, GDU, 0.0, &io, &new_tok);
    TEST_CHECK(new_tok != old_tok && witness_rec_commit(&r, 1, &io, new_tok, NULL, NULL), "cone set: a fresh infer after the re-freeze commits");
    witness_record_t u;
    witness_rec_reset(&u, false, 0);
    TEST_CHECK(witness_rec_freeze_cone_set(&u, cones, 1) == WITNESS_FREEZE_NO_SETUP && !u.cones_frozen, "cone set: refused before setup, with the reason");
    const int bad[3] = {1, -1, 2};
    TEST_CHECK(witness_rec_freeze_cone_set(&r, bad, 1) == WITNESS_FREEZE_BAD_CONE && r.cone_gen == 8, "cone set: a negative index is refused, with the reason, and the set is kept");
    witness_rec_reset(&r, false, 0);
    TEST_CHECK(!r.cones_frozen && r.pinned_zone == -1 && r.net_min == 0 && r.cone_set[2] == -1, "reset clears the WP7b fields");
}

static void test_event_notes(void)
{
    char b[16];
    const int s310[3] = {3, 1, 0}, s320[3] = {3, 2, 0};
    TEST_CHECK(witness_rec_note_obs(b, sizeof b, "6", s310, 14.3, false) == 11 && strcmp(b, "6 310 +14.3") == 0, "note: obs \"6 310 +14.3\"");
    witness_rec_note_obs(b, sizeof b, "05HALF", s320, -4.0, true);
    TEST_CHECK(strcmp(b, "05H 320 -4.0r") == 0, "note: obs ramp, 05HALF -> 05H");
    witness_rec_note_obs(b, sizeof b, "5HALF", s310, 0.0, false);
    TEST_CHECK(strcmp(b, "5H 310 +0.0") == 0, "note: 5HALF -> 5H");
    witness_rec_note_anchor(b, sizeof b, "6", s310, 34.0);
    TEST_CHECK(strcmp(b, "6 310 a34") == 0, "note: anchoring \"6 310 a34\"");
    witness_rec_note_learn(b, sizeof b, 2, WITNESS_LEARN_NOTE_N, 3.0, 5);
    TEST_CHECK(strcmp(b, "z2 +3.0 n5") == 0, "note: learn n");
    witness_rec_note_learn(b, sizeof b, 2, WITNESS_LEARN_NOTE_BIG, 9.0, 0);
    TEST_CHECK(strcmp(b, "z2 +9.0 big") == 0, "note: learn big");
    witness_rec_note_learn(b, sizeof b, 2, WITNESS_LEARN_NOTE_UNDO, 0, 0);
    TEST_CHECK(strcmp(b, "z2 undo") == 0, "note: learn undo");
    witness_rec_note_learn(b, sizeof b, 2, WITNESS_LEARN_NOTE_RESET, 0, 0);
    TEST_CHECK(strcmp(b, "z2 reset") == 0, "note: learn reset");
    witness_rec_note_learn(b, sizeof b, 2, WITNESS_LEARN_NOTE_CAL, 0, 0);
    TEST_CHECK(strcmp(b, "z2 cal") == 0, "note: learn cal");
    witness_rec_note_trim(b, sizeof b, 4, 6.0);
    TEST_CHECK(strcmp(b, "seg4 +6.0") == 0, "note: trim");
    // longest forms: every cone label, +-25.0 trims, +-99.9 offsets, three-digit t_x and n, all fit 15 characters
    size_t worst = 0;
    for (int i = 0; i < cone_table_count(); i++) {
        witness_rec_note_obs(b, sizeof b, cone_table_get(i)->cone_label, s320, -99.9, true);
        if (strlen(b) > worst) worst = strlen(b);
        witness_rec_note_anchor(b, sizeof b, cone_table_get(i)->cone_label, s320, 999.0);
        if (strlen(b) > worst) worst = strlen(b);
    }
    witness_rec_note_learn(b, sizeof b, 3, WITNESS_LEARN_NOTE_N, -25.0, 99);
    if (strlen(b) > worst) worst = strlen(b);
    witness_rec_note_trim(b, sizeof b, 11, -25.0);
    if (strlen(b) > worst) worst = strlen(b);
    TEST_CHECK(worst <= 15, "note: every format at its longest fits the 16-byte field (15 characters)");
}

static void test_limited_by_names(void)
{
    TEST_CHECK(strcmp(witness_limited_by_name(WITNESS_LIM_ADD_MAX), "add_max") == 0, "limited_by: add_max");
    TEST_CHECK(strcmp(witness_limited_by_name(WITNESS_LIM_NONE), "none") == 0 && strcmp(witness_limited_by_name(WITNESS_LIM_GUARD_CAP), "guard_cap") == 0 &&
                   strcmp(witness_limited_by_name(WITNESS_LIM_CORR_60), "corr_60") == 0 && strcmp(witness_limited_by_name(WITNESS_LIM_DWELL_MAX), "dwell_max") == 0,
               "limited_by: the other names");
    for (int i = (int)WITNESS_LIM_NONE; i <= (int)WITNESS_LIM_ADD_MAX; i++)
        TEST_CHECK(strstr(witness_limited_by_name((witness_limited_by_t)i), "add_30") == NULL, "limited_by: no name is add_30");
}

static void test_snapshot_wp7b(void)
{
    witness_record_t r;
    fresh_hot(&r, 0x03);
    witness_rec_commit_anchor(&r, 1, 22.0, 0.0, witness_rec_zone_token(&r, 1));
    witness_rec_snap_t sn;
    witness_rec_snapshot(&r, &sn);
    TEST_CHECK(sn.z[1].anchored && sn.z[1].tx_min == 22.0f && sn.z[1].observed && !sn.z[0].anchored, "snapshot: anchored flag and t_x per zone");
}

// ---- WP7c: decision 68 caller duties (a)-(e) ----
static witness_inference_t wi_bent(double dt)
{
    witness_inference_t f;
    memset(&f, 0, sizeof f);
    f.status = WITNESS_INF_OK;
    f.dt_new = dt;
    f.dt_lo = dt - 1.0;
    f.dt_hi = dt + 1.0;
    f.dt_cap = dt;
    return f;
}

static witness_inference_t wi_lb(double lo)
{
    witness_inference_t f;
    memset(&f, 0, sizeof f);
    f.status = WITNESS_INF_OK;
    f.look_again = true;
    f.dt_new = lo;
    f.dt_lo = lo;
    f.dt_hi = INFINITY;
    return f;
}

typedef struct {
    witness_record_t r;
    witness_inference_t f[3];
    const witness_inference_t *p[WITNESS_REC_ZONES];
    witness_tc_out_t ctl, disp;
    uint32_t tok;           // witness_rec_tc_token at the last eval
    int n_z[WITNESS_REC_ZONES];
    double l_z[WITNESS_REC_ZONES];
} tcx_t;

// Three placed zones {0,1,2}; p[z] = &f[z] for z < 3.
static void tcx_init(tcx_t *x, double d0, double d1, double d2)
{
    memset(x, 0, sizeof *x);
    fresh(&x->r, 0x07);
    x->f[0] = wi_bent(d0);
    x->f[1] = wi_bent(d1);
    x->f[2] = wi_bent(d2);
    for (int z = 0; z < 3; z++) x->p[z] = &x->f[z];
}

static void tcx_eval(tcx_t *x)
{
    witness_rec_tc_eval_ctl(&x->r, x->p, &x->ctl);
    witness_rec_tc_eval_disp(&x->r, x->p, x->n_z, x->l_z, &x->disp);
    x->tok = witness_rec_tc_token(&x->r);
}

static bool tcx_commit(tcx_t *x) { return witness_rec_tc_commit(&x->r, x->tok, x->p, x->n_z, x->l_z); }

// (a) the control evaluation carries NO learned data: a learned excess never reaches the step, the flags or the latch
static void test_wp7c_a_no_learned_in_control(void)
{
    tcx_t x;
    tcx_init(&x, 0.0, 0.0, 12.0); // zone 2 BEHIND by 12 C
    const int n_z[WITNESS_REC_ZONES] = {3, 3, 3, 0};
    const double l_z[WITNESS_REC_ZONES] = {0.0, 0.0, 40.0, 0.0}; // and learned 40 C behind the median of the learned zones
    witness_rec_tc_eval_ctl(&x.r, x.p, &x.ctl);
    witness_rec_tc_eval_disp(&x.r, x.p, n_z, l_z, &x.disp);
    TEST_CHECK((x.ctl.reason[2] & WITNESS_TC_REASON_BEHIND) && !(x.ctl.reason[2] & WITNESS_TC_REASON_LEARNED_BEHIND), "wp7c a: control output has no learned reason");
    TEST_CHECK(fabs(x.ctl.excess_behind_c[2] - 12.0) < 1e-9, "wp7c a: control excess is the look's 12 C, never the learned 40 C");
    TEST_CHECK((x.disp.reason[2] & WITNESS_TC_REASON_LEARNED_BEHIND) != 0u && x.disp.excess_behind_c[2] >= 40.0 - 1e-9, "wp7c a: the display evaluation does carry the learned excess");
    witness_zone_in_t zi;
    witness_trim_zone_t tz;
    memset(&zi, 0, sizeof zi);
    memset(&tz, 0, sizeof tz);
    witness_rec_tc_zone_fill(&x.r, &x.ctl, 2, x.p[2], &zi, &tz);
    TEST_CHECK(tz.step_c == (float)witness_trim_flag_step_c(12.0) && tz.step_c < 25.0f, "wp7c a/d: the step comes from the look's lag, not the learned excess");
    // a zone flagged only by learned data drives nothing
    tcx_init(&x, 0.0, 0.0, 0.0);
    witness_rec_tc_eval_ctl(&x.r, x.p, &x.ctl);
    witness_rec_tc_eval_disp(&x.r, x.p, n_z, l_z, &x.disp);
    TEST_CHECK(x.ctl.mask == 0u && witness_tc_behind_mask(&x.ctl) == 0u, "wp7c a: nothing flagged in control when only the learned offset is off");
    TEST_CHECK((x.disp.reason[2] & WITNESS_TC_REASON_LEARNED_BEHIND) != 0u && witness_tc_behind_mask(&x.disp) == 0u, "wp7c a: a learned reason never joins the behind mask");
}

// (b) the behind-mask latch
static void test_wp7c_b_latch(void)
{
    tcx_t x;
    tcx_init(&x, 0.0, 0.0, 12.0);
    tcx_eval(&x);
    witness_zone_in_t zi[3];
    witness_trim_zone_t tz[3];
    memset(zi, 0, sizeof zi);
    memset(tz, 0, sizeof tz);
    for (int z = 0; z < 3; z++) witness_rec_tc_zone_fill(&x.r, &x.ctl, z, x.p[z], &zi[z], &tz[z]);
    TEST_CHECK(!tz[0].odd && !tz[1].odd && tz[2].odd, "wp7c b: this look's BEHIND zone is odd for the solve");
    TEST_CHECK(x.r.odd_mask == 0u, "wp7c b: a solve input (preview) never latches");
    TEST_CHECK(tcx_commit(&x), "wp7c fixture: commit accepted");
    TEST_CHECK(x.r.odd_mask == 0x04u, "wp7c b: the accepted apply latches the behind mask");
    // a later look where nobody is flagged: the latch holds, also for a zone not in the request (o NULL = the learned-start solve)
    memset(&zi[2], 0, sizeof zi[2]);
    memset(&tz[2], 0, sizeof tz[2]);
    witness_rec_tc_zone_fill(&x.r, NULL, 2, NULL, &zi[2], &tz[2]);
    TEST_CHECK(tz[2].odd && !tz[2].ahead && tz[2].step_c == 0.0f && !zi[2].lb_only, "wp7c b: the latch holds without a look");
    tcx_t y = x; // healthy looks later
    for (int z = 0; z < 3; z++) y.p[z] = &y.f[z];
    y.f[0] = wi_bent(0.0); y.f[1] = wi_bent(0.0); y.f[2] = wi_bent(0.0);
    tcx_eval(&y);
    memset(&tz[2], 0, sizeof tz[2]);
    witness_rec_tc_zone_fill(&y.r, &y.ctl, 2, y.p[2], &zi[2], &tz[2]);
    TEST_CHECK(tz[2].odd, "wp7c b: the latch holds over a healthy look");
    // replaced_prev clears this zone (and only it) before this look's own mask joins
    y.f[2].replaced_prev = true;
    memset(&tz[2], 0, sizeof tz[2]);
    witness_rec_tc_zone_fill(&y.r, &y.ctl, 2, y.p[2], &zi[2], &tz[2]);
    TEST_CHECK(!tz[2].odd, "wp7c b: a replacing look clears the zone's latch for the solve");
    TEST_CHECK(tcx_commit(&y), "wp7c fixture: commit accepted");
    TEST_CHECK(y.r.odd_mask == 0u, "wp7c b: replaced_prev clears the latch on commit");
    // a replacing look that is itself BEHIND re-latches
    y.f[2] = wi_bent(12.0);
    y.f[2].replaced_prev = true;
    tcx_eval(&y);
    TEST_CHECK(tcx_commit(&y), "wp7c fixture: commit accepted");
    TEST_CHECK(y.r.odd_mask == 0x04u, "wp7c b: clear first, then this look's mask: a replacing BEHIND look re-latches");
    // clear is per zone: zone 0 stays latched
    tcx_t w;
    tcx_init(&w, 12.0, 0.0, 0.0);
    tcx_eval(&w);
    TEST_CHECK(tcx_commit(&w), "wp7c fixture: commit accepted");
    w.f[0] = wi_bent(0.0); w.f[1] = wi_bent(0.0); w.f[2] = wi_bent(0.0);
    w.f[2].replaced_prev = true;
    tcx_eval(&w);
    TEST_CHECK(tcx_commit(&w), "wp7c fixture: commit accepted");
    TEST_CHECK(w.r.odd_mask == 0x01u, "wp7c b: replaced_prev of zone 2 does not clear zone 0");
    // UPRIGHT_LB latches too; AHEAD never
    tcx_t u;
    tcx_init(&u, 0.0, 0.0, 0.0);
    u.f[2] = wi_lb(20.0);
    tcx_eval(&u);
    TEST_CHECK(tcx_commit(&u), "wp7c fixture: commit accepted");
    TEST_CHECK(u.r.odd_mask == 0x04u, "wp7c b: an all-Upright lower bound 20 C above the bending zones latches");
    tcx_t a;
    tcx_init(&a, -12.0, 0.0, 0.0);
    tcx_eval(&a);
    TEST_CHECK(tcx_commit(&a), "wp7c fixture: commit accepted");
    TEST_CHECK(a.r.odd_mask == 0u, "wp7c b: AHEAD never latches");
    // zones_differ: nothing is latched, flagged or rewritten
    tcx_t d;
    tcx_init(&d, 0.0, 12.0, 0.0);
    d.p[2] = NULL; // only two zones observed at this apply: they differ, no zone can be named
    tcx_eval(&d);
    TEST_CHECK(d.disp.zones_differ && d.ctl.mask == 0u && !d.ctl.zones_differ, "wp7c b: two bending zones that differ: the control output is wiped");
    TEST_CHECK(tcx_commit(&d), "wp7c fixture: commit accepted");
    TEST_CHECK(d.r.odd_mask == 0u, "wp7c b: zones_differ latches nothing");
    // an unplaced zone's inference is ignored
    tcx_t n;
    tcx_init(&n, 0.0, 0.0, 12.0);
    n.r.z[2].placed = false;
    tcx_eval(&n);
    TEST_CHECK(n.ctl.mask == 0u, "wp7c b: a zone without a placed set is never marked");
}

// kind per set observed at THIS apply
static void test_wp7c_kind_per_apply(void)
{
    tcx_t x;
    tcx_init(&x, 0.0, 12.0, 0.0);
    x.r.z[2].observed = true; // zone 2 answered earlier in the firing, but is not in this request
    x.p[2] = NULL;
    tcx_eval(&x);
    TEST_CHECK(x.disp.zones_differ && x.ctl.mask == 0u, "wp7c kind: a zone not observed at this apply is NONE, however it answered earlier (two bending zones differ)");
    x.p[2] = &x.f[2];
    tcx_eval(&x);
    TEST_CHECK((x.ctl.reason[1] & WITNESS_TC_REASON_BEHIND) != 0u, "wp7c kind: with the third zone at this apply zone 1 is BEHIND");
    // an all-Upright set enters as its lower bound only when finite
    x.f[2] = wi_lb(-INFINITY);
    tcx_eval(&x);
    TEST_CHECK(x.ctl.reason[2] == 0u, "wp7c kind: an Upright set with an open lower bound is NONE");
    // a refused look marks nothing in control; IMPLAUSIBLE is evaluated for the display only
    x.f[2] = wi_bent(0.0);
    x.f[1] = wi_bent(60.0);
    x.f[1].status = WITNESS_INF_IMPLAUSIBLE;
    tcx_eval(&x);
    TEST_CHECK(x.ctl.mask == 0u && x.ctl.excess_behind_c[1] == 0.0, "wp7c kind: a refused look marks nothing in the control output");
    TEST_CHECK((x.disp.reason[1] & WITNESS_TC_REASON_BEHIND) != 0u, "wp7c kind: an IMPLAUSIBLE look still warns in the display output");
    x.f[1].status = WITNESS_INF_ORDER;
    tcx_eval(&x);
    TEST_CHECK(x.disp.mask == 0u, "wp7c kind: other refusals are not evaluated");
}

// (c) the lb_only rewrite
static void test_wp7c_c_lb_only(void)
{
    tcx_t x;
    tcx_init(&x, 0.0, 0.0, 0.0);
    x.f[2] = wi_lb(20.0);
    tcx_eval(&x);
    witness_zone_in_t zi[3];
    witness_trim_zone_t tz[3];
    memset(zi, 0, sizeof zi);
    memset(tz, 0, sizeof tz);
    for (int z = 0; z < 3; z++) witness_rec_tc_zone_fill(&x.r, &x.ctl, z, x.p[z], &zi[z], &tz[z]);
    TEST_CHECK(zi[2].lb_only && zi[2].observed && zi[2].has_dt_cap && zi[2].dt_in_use == 20.0 && zi[2].dt_cap == 20.0, "wp7c c: the lower-bound driver is rewritten (observed, dt_in_use = dt_cap = dt_lo, has_dt_cap, lb_only)");
    TEST_CHECK(!zi[0].lb_only && !zi[1].lb_only && !zi[0].observed && !zi[1].observed, "wp7c c: the bending zones are not rewritten");
    TEST_CHECK(tz[2].odd && tz[2].step_c >= 10.0f, "wp7c c/d: the lb zone is odd and has its flagged step");
    // zones_differ: no rewrite, even when the output still names the zone UPRIGHT_LB (lb_driver refuses)
    {
        witness_tc_out_t fo;
        memset(&fo, 0, sizeof fo);
        fo.zones_differ = true;
        fo.differ_c = 14.0;
        fo.reason[2] = WITNESS_TC_REASON_UPRIGHT_LB;
        fo.excess_behind_c[2] = 20.0;
        fo.mask = 4u;
        memset(zi, 0, sizeof zi);
        memset(tz, 0, sizeof tz);
        witness_rec_tc_zone_fill(&x.r, &fo, 2, x.p[2], &zi[2], &tz[2]);
        TEST_CHECK(!zi[2].lb_only && !zi[2].observed && !tz[2].odd && tz[2].step_c == 0.0f, "wp7c c: zones_differ: no lower-bound rewrite, no odd, no step");
    }
    // not a driver: an Upright set only slightly above the bending zones (below TH/2), or a bent zone, or a non-finite lb
    tcx_t m;
    tcx_init(&m, 0.0, 0.0, 0.0);
    m.f[2] = wi_lb(3.0);
    tcx_eval(&m);
    memset(zi, 0, sizeof zi);
    witness_rec_tc_zone_fill(&m.r, &m.ctl, 2, m.p[2], &zi[2], &tz[2]);
    TEST_CHECK(!zi[2].lb_only && !zi[2].observed, "wp7c c: an Upright lower bound below TH/2 over the bending zones is not a driver");
    m.f[2] = wi_lb(20.0);
    m.f[2].dt_lo = INFINITY; // not finite: refused by the rewrite even when called with a driver
    witness_tc_out_t fake = x.ctl;
    memset(&zi[2], 0, sizeof zi[2]);
    witness_rec_tc_zone_fill(&m.r, &fake, 2, m.p[2], &zi[2], &tz[2]);
    TEST_CHECK(!zi[2].lb_only, "wp7c c: a non-finite dt_lo is never rewritten");
    m.f[2] = wi_bent(20.0);
    memset(&zi[2], 0, sizeof zi[2]);
    witness_rec_tc_zone_fill(&m.r, &fake, 2, m.p[2], &zi[2], &tz[2]);
    TEST_CHECK(!zi[2].lb_only && !zi[2].observed, "wp7c c: a bent (non look-again) zone is never rewritten");
    m.f[2] = wi_lb(20.0);
    m.f[2].status = WITNESS_INF_ORDER;
    memset(&zi[2], 0, sizeof zi[2]);
    witness_rec_tc_zone_fill(&m.r, &fake, 2, m.p[2], &zi[2], &tz[2]);
    TEST_CHECK(!zi[2].lb_only, "wp7c c: a refused look is never rewritten");
    memset(&zi[2], 0, sizeof zi[2]);
    witness_rec_tc_zone_fill(&m.r, &fake, 2, NULL, &zi[2], &tz[2]);
    TEST_CHECK(!zi[2].lb_only, "wp7c c: a zone not in the request is never rewritten");
}

// M1 + (d)
static void test_wp7c_ahead_and_step(void)
{
    tcx_t x;
    tcx_init(&x, -12.0, 0.0, 0.0);
    tcx_eval(&x);
    witness_zone_in_t zi[3];
    witness_trim_zone_t tz[3];
    memset(zi, 0, sizeof zi);
    memset(tz, 0, sizeof tz);
    for (int z = 0; z < 3; z++) witness_rec_tc_zone_fill(&x.r, &x.ctl, z, x.p[z], &zi[z], &tz[z]);
    TEST_CHECK(tz[0].ahead && !tz[1].ahead && !tz[2].ahead, "wp7c M1: only the AHEAD-flagged zone has tz.ahead");
    TEST_CHECK(!tz[0].odd, "wp7c M1: AHEAD is not odd");
    TEST_CHECK(tz[0].step_c == (float)witness_trim_flag_step_c(12.0), "wp7c d: step from the AHEAD zone's lag");
    TEST_CHECK(tz[1].step_c == 0.0f && tz[2].step_c == 0.0f, "wp7c d: unflagged zones keep the default step (0 = 10 C)");
    // this look's flag only: the next healthy look has ahead false
    tcx_t y;
    tcx_init(&y, 0.0, 0.0, 0.0);
    memset(&tz[0], 0, sizeof tz[0]);
    witness_rec_tc_zone_fill(&y.r, &y.ctl, 0, y.p[0], &zi[0], &tz[0]);
    tcx_eval(&y);
    witness_rec_tc_zone_fill(&y.r, &y.ctl, 0, y.p[0], &zi[0], &tz[0]);
    TEST_CHECK(!tz[0].ahead, "wp7c M1: ahead is per look, never latched");
    tcx_t z40;
    tcx_init(&z40, 0.0, 0.0, 40.0);
    tcx_eval(&z40);
    witness_rec_tc_zone_fill(&z40.r, &z40.ctl, 2, z40.p[2], &zi[2], &tz[2]);
    TEST_CHECK(tz[2].step_c == 25.0f, "wp7c d: a 40 C lag is clamped to the 25 C step");
}

// run summary and the latest look
static void test_wp7c_summary_and_items(void)
{
    tcx_t x;
    tcx_init(&x, 0.0, 0.0, 12.0);
    tcx_eval(&x);
    witness_tc_sum_t s;
    witness_rec_tc_pack(&x.disp, &s);
    TEST_CHECK(tcx_commit(&x), "wp7c fixture: commit accepted");
    TEST_CHECK(x.r.tc_seen && x.r.tc_last.reason[2] == (uint8_t)WITNESS_TC_REASON_BEHIND && fabsf(x.r.tc_last.behind_c[2] - 12.0f) < 1e-4f, "wp7c: the latest output is kept in the record");
    x.f[2] = wi_bent(25.0);
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x), "wp7c fixture: commit accepted");
    x.f[2] = wi_bent(0.0);
    x.f[0] = wi_bent(-14.0);
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x), "wp7c fixture: commit accepted");
    TEST_CHECK(x.r.tc_last.reason[2] == 0u && x.r.tc_last.reason[0] == (uint8_t)WITNESS_TC_REASON_AHEAD, "wp7c: tc_last is the latest look only");
    TEST_CHECK((x.r.tc_run.reason[2] & WITNESS_TC_REASON_BEHIND) && (x.r.tc_run.reason[0] & WITNESS_TC_REASON_AHEAD), "wp7c: the run latch ORs the reasons across looks");
    TEST_CHECK(fabsf(x.r.tc_run.behind_c[2] - 25.0f) < 1e-4f && fabsf(x.r.tc_run.ahead_c[0] - 14.0f) < 1e-4f, "wp7c: the run latch keeps the largest excess per zone and direction");
    witness_tc_item_t it[WITNESS_REC_TC_ITEMS];
    const int n = witness_rec_tc_items(&x.r.tc_run, it, WITNESS_REC_TC_ITEMS);
    TEST_CHECK(n == 2 && it[0].zone == 0 && it[0].reason == WITNESS_TC_ITEM_AHEAD && it[1].zone == 2 && it[1].reason == WITNESS_TC_ITEM_BEHIND && fabsf(it[1].excess_c - 25.0f) < 1e-4f, "wp7c: tc_suspect items");
    // behind_at_least from an all-Upright lower bound; learned reasons surface only through the display output
    tcx_t u;
    tcx_init(&u, 0.0, 0.0, 0.0);
    u.f[2] = wi_lb(20.0);
    tcx_eval(&u);
    TEST_CHECK(tcx_commit(&u), "wp7c fixture: commit accepted");
    witness_rec_tc_items(&u.r.tc_run, it, WITNESS_REC_TC_ITEMS);
    TEST_CHECK(u.r.tc_run.reason[2] & WITNESS_TC_REASON_UPRIGHT_LB, "wp7c: an all-Upright lower bound is in the run summary");
    TEST_CHECK(witness_rec_tc_items(&u.r.tc_run, it, 1) == 1 && it[0].reason == WITNESS_TC_ITEM_BEHIND_AT_LEAST, "wp7c: behind_at_least");
    // a reset run clears everything; zones_differ latched
    tcx_t d;
    tcx_init(&d, 0.0, 12.0, 0.0);
    d.p[2] = NULL;
    tcx_eval(&d);
    TEST_CHECK(tcx_commit(&d), "wp7c fixture: commit accepted");
    TEST_CHECK(d.r.tc_run.differ && d.r.tc_run.differ_c >= 10.0f, "wp7c: zones_differ and its spread are latched for the summary");
    witness_rec_reset(&d.r, false, 1);
    TEST_CHECK(!d.r.tc_seen && !d.r.tc_run.differ && d.r.odd_mask == 0u, "wp7c: a new run starts clean");
}

// Decision 69 (TC-fault option 1): a look that flags a zone / direction no earlier look of the firing flagged asks for a follow-up look
static void test_wp7c_followup_look(void)
{
    tcx_t x;
    tcx_init(&x, 0.0, 0.0, 0.0);
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.tc_last.followup_min == 0u, "d69: a look that flags nothing asks for no follow-up");
    x.f[2] = wi_bent(12.0);
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.tc_last.followup_min == (uint8_t)WITNESS_TC_FOLLOWUP_LOOK_MIN, "d69: the first BEHIND flag of a zone asks for a look in 10 min");
    TEST_CHECK(x.r.tc_run.followup_min == 0u, "d69: the run latch carries no follow-up time");
    TEST_CHECK(x.r.fu_armed && x.r.fu_due_at_s == x.r.tc_now_s + 600u, "WP11: the follow-up is server state: armed, due at look time + 10 min");
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.tc_last.followup_min == 0u && !x.r.fu_armed, "d69: the same zone flagged the same way again asks for nothing more (and disarms the pending follow-up)");
    x.f[2] = wi_bent(0.0);
    x.f[0] = wi_bent(-14.0);
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.tc_last.followup_min == 0u && (x.r.tc_last.reason[0] & WITNESS_TC_REASON_AHEAD), "d69: an AHEAD flag asks for no follow-up");
    x.f[0] = wi_bent(0.0);
    x.f[1] = wi_bent(12.0);
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.tc_last.followup_min == (uint8_t)WITNESS_TC_FOLLOWUP_LOOK_MIN, "d69: a second zone flagged BEHIND asks again");
    // a learned reason alone is not a flag
    tcx_t u;
    tcx_init(&u, 0.0, 0.0, 0.0);
    for (int z = 0; z < 3; z++) u.n_z[z] = 3;
    u.l_z[2] = 40.0; /* learned 40 C behind the median of the learned zones */
    tcx_eval(&u);
    TEST_CHECK(tcx_commit(&u) && u.r.tc_last.followup_min == 0u && (u.r.tc_last.reason[2] & WITNESS_TC_REASON_LEARNED_BEHIND), "d69: a learned-only flag asks for no follow-up");
    // zones_differ names nobody: nothing to follow up
    tcx_t d;
    tcx_init(&d, 0.0, 12.0, 0.0);
    d.p[2] = NULL;
    tcx_eval(&d);
    TEST_CHECK(tcx_commit(&d) && d.r.tc_last.followup_min == 0u, "d69: zones_differ asks for no follow-up");
}

// LOW-2 / LOW-3: a zones_differ look asks for nothing and leaves the follow-up memory alone; a replacement makes the zone ask again
static void test_wp7c_followup_differ_and_replace(void)
{
    tcx_t x;
    tcx_init(&x, 0.0, 12.0, 0.0); // two bending zones differ, zone 2 all-Upright at a low lower bound: zones_differ names nobody
    x.p[2] = NULL; // zone 2 is not in the request: two bending zones differ by 12 C, nobody can be named (zones_differ)
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.tc_run.differ && x.r.tc_last.followup_min == 0u && x.r.fu_mask == 0u && x.r.odd_mask == 0u, "d69 LOW-2: a zones_differ look asks for nothing and remembers nothing");
    x.p[2] = &x.f[2];
    x.f[1] = wi_bent(0.0);
    x.f[2] = wi_bent(12.0);
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.tc_last.followup_min == (uint8_t)WITNESS_TC_FOLLOWUP_LOOK_MIN, "d69 LOW-2: the first real flag afterwards still asks");
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.tc_last.followup_min == 0u, "d69: the same flag again asks for nothing");
    x.f[2].replaced_prev = true; // decision 55: a replacing look restarts the zone
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.tc_last.followup_min == (uint8_t)WITNESS_TC_FOLLOWUP_LOOK_MIN && x.r.odd_mask == 0x04u, "d69 LOW-3: a re-flag after a replacement asks again");
    x.f[2].replaced_prev = false;
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.tc_last.followup_min == 0u, "d69 LOW-3: and then not again");
}

// Decision 70 (owner refinement 2026-12-16): the start-blocking suspect-thermocouple latch is lenient: gross excess (>= 30 C beyond the learned
// offset) on >= 2 accepted looks; anything less is a non-blocking warning. Two counted looks must be >= WITNESS_TC_FOLLOWUP_LOOK_MIN apart.
static void tcx_later(tcx_t *x, unsigned minutes) { x->r.tc_now_s += minutes * 60u; }

static witness_inference_t wi_implausible(double dt)
{
    witness_inference_t f = wi_bent(dt);
    f.status = WITNESS_INF_IMPLAUSIBLE;
    return f;
}

static void test_d70_gross_latch_thresholds(void)
{
    TEST_CHECK(WITNESS_TC_BLOCK_EXCESS_C == 30.0 && WITNESS_TC_BLOCK_LOOKS == 2, "d70: the named thresholds are 30 C and 2 looks");
    TEST_CHECK(witness_rec_gross_count(0, 29.9, 0.0) == 0, "d70: 29.9 C does not count");
    TEST_CHECK(witness_rec_gross_count(0, 30.0, 0.0) == 1, "d70: 30 C counts");
    TEST_CHECK(witness_rec_gross_count(1, 45.0, 20.0) == 1, "d70: 45 C with a learned part of 20 C is 25 C unexplained: does not count");
    TEST_CHECK(witness_rec_gross_count(1, 49.9, 20.0) == 1, "d70: 49.9 - 20 = 29.9 does not count");
    TEST_CHECK(witness_rec_gross_count(1, 50.0, 20.0) == 2, "d70: 50 - 20 = 30 counts");
    TEST_CHECK(witness_rec_gross_count(1, 35.0, -20.0) == 2, "d70: a negative learned part does not shrink the excess");
    TEST_CHECK(witness_rec_gross_count(255, 99.0, 0.0) == 255, "d70: the counter saturates");
    // through the commit: zone 2 reads 30 C behind zones 0 and 1
    tcx_t x;
    tcx_init(&x, 0.0, 0.0, 30.0);
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.gross_cnt[2] == 1u && x.r.gross_mask == 0u && x.r.warn_mask == 0x04u, "d70: ONE gross look warns but does not latch");
    tcx_later(&x, 10);
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.gross_cnt[2] == 2u && x.r.gross_mask == 0x04u, "d70: the SECOND gross look (10 min later) latches the zone");
    tcx_t y;
    tcx_init(&y, 0.0, 0.0, 29.0);
    tcx_eval(&y);
    TEST_CHECK(tcx_commit(&y), "d70 fixture: commit");
    tcx_later(&y, 10);
    tcx_eval(&y);
    TEST_CHECK(tcx_commit(&y) && y.r.gross_cnt[2] == 0u && y.r.gross_mask == 0u && y.r.warn_mask == 0x04u, "d70: 29 C twice only warns, never latches");
    // item 3: the SAME evidence twice (a repeated commit seconds / minutes apart) is ONE look
    tcx_t s;
    tcx_init(&s, 0.0, 0.0, 40.0);
    tcx_eval(&s);
    TEST_CHECK(tcx_commit(&s) && s.r.gross_cnt[2] == 1u, "d70 fixture: first gross look");
    tcx_eval(&s);
    TEST_CHECK(tcx_commit(&s) && s.r.gross_cnt[2] == 1u && s.r.gross_mask == 0u, "d70: an identical look committed again at once does not count twice");
    tcx_later(&s, 9);
    tcx_eval(&s);
    TEST_CHECK(tcx_commit(&s) && s.r.gross_cnt[2] == 1u && s.r.gross_mask == 0u, "d70: 9 min later is still the same look");
    tcx_later(&s, 1);
    tcx_eval(&s);
    TEST_CHECK(tcx_commit(&s) && s.r.gross_cnt[2] == 2u && s.r.gross_mask == 0x04u, "d70: 10 min after the first counted look the second counts");
    // item 4: the learned part is the RUN-START L_z0 beyond the median of the learned zones (the frame the median-based excess uses)
    tcx_t w;
    tcx_init(&w, 0.0, 0.0, 30.0);
    for (int z = 0; z < 3; z++) w.n_z[z] = 3;
    (void)witness_rec_set_lz0(&w.r, 2, 5.0); // run start: zone 2 learned 5 C behind zones 0 and 1 (median 0)
    TEST_CHECK(fabs(witness_rec_learned_part(&w.r, 2, w.n_z) - 5.0) < 1e-9 && witness_rec_learned_part(&w.r, 0, w.n_z) == 0.0,
               "d70: learned part = max(0, L_z0 - median)");
    w.n_z[2] = 0;
    TEST_CHECK(witness_rec_learned_part(&w.r, 2, w.n_z) == 0.0, "d70: a zone without learned data has no learned part");
    w.n_z[2] = 3;
    tcx_eval(&w);
    TEST_CHECK(tcx_commit(&w), "d70 fixture: commit");
    tcx_later(&w, 10);
    tcx_eval(&w);
    TEST_CHECK(tcx_commit(&w) && w.r.gross_mask == 0u && w.r.warn_mask == 0x04u, "d70: 30 C raw with a learned part of 5 C is below the gross threshold: warning only");
    // the frame is the MEDIAN of the learned zones: run-start L_z0 {10, 10, 15} leaves 5 C of the zone's offset unexplained by its peers, not 15
    tcx_t mf;
    tcx_init(&mf, 0.0, 0.0, 38.0);
    for (int z = 0; z < 3; z++) mf.n_z[z] = 3;
    (void)witness_rec_set_lz0(&mf.r, 0, 10.0);
    (void)witness_rec_set_lz0(&mf.r, 1, 10.0);
    (void)witness_rec_set_lz0(&mf.r, 2, 15.0);
    TEST_CHECK(fabs(witness_rec_learned_part(&mf.r, 2, mf.n_z) - 5.0) < 1e-9, "d70: the learned part is L_z0 minus the median of the learned zones (5 C), not L_z0 itself");
    tcx_eval(&mf);
    TEST_CHECK(tcx_commit(&mf) && mf.r.gross_cnt[2] == 1u, "d70: 38 C minus the 5 C median-frame part counts (33 C)");
    // a learn_big step (L_z moving at look 1) does not hide the later gross look: only lz0 and the CURRENT n matter, never the l_z the look passes
    tcx_t lb;
    tcx_init(&lb, 0.0, 0.0, 30.0);
    for (int z = 0; z < 3; z++) lb.n_z[z] = 3;
    lb.l_z[2] = 25.0; // after a big learn step the live L_z is 25 C, lz0 stays 0
    tcx_eval(&lb);
    TEST_CHECK(tcx_commit(&lb) && lb.r.gross_cnt[2] == 1u, "d70: a learn_big at look 1 does not stop the look counting");
    tcx_later(&lb, 10);
    tcx_eval(&lb);
    TEST_CHECK(tcx_commit(&lb) && lb.r.gross_mask == 0x04u, "d70: and the second look still latches");
    // AHEAD (reads low) never counts; a replacement restarts the count
    tcx_t a;
    tcx_init(&a, 0.0, 0.0, -40.0);
    tcx_eval(&a);
    TEST_CHECK(tcx_commit(&a) && a.r.gross_cnt[2] == 0u && a.r.warn_mask == 0u, "d70: an AHEAD (reading low) flag never counts or warns");
    tcx_t r;
    tcx_init(&r, 0.0, 0.0, 40.0);
    tcx_eval(&r);
    TEST_CHECK(tcx_commit(&r) && r.r.gross_cnt[2] == 1u, "d70 fixture: first gross look");
    r.f[2].replaced_prev = true;
    tcx_later(&r, 10);
    tcx_eval(&r);
    TEST_CHECK(tcx_commit(&r) && r.r.gross_cnt[2] == 1u && r.r.gross_mask == 0u, "d70: a replacing look restarts the count: still one look");
    // zones_differ names nobody: nothing counts
    tcx_t d;
    tcx_init(&d, 0.0, 40.0, 0.0);
    d.p[2] = NULL;
    tcx_eval(&d);
    TEST_CHECK(tcx_commit(&d) && d.r.gross_cnt[1] == 0u && d.r.warn_mask == 0u, "d70: a zones_differ look counts nothing");
    // a new bit marks the record for the store hand-off (item 5)
    tcx_t n;
    tcx_init(&n, 0.0, 0.0, 40.0);
    tcx_eval(&n);
    TEST_CHECK(tcx_commit(&n) && n.r.suspect_dirty, "d70: a new warn bit marks the record for the suspect store hand-off");
    n.r.suspect_dirty = false;
    tcx_later(&n, 1);
    tcx_eval(&n);
    TEST_CHECK(tcx_commit(&n) && !n.r.suspect_dirty, "d70: nothing new, nothing to hand off");
    tcx_later(&n, 10);
    tcx_eval(&n);
    TEST_CHECK(tcx_commit(&n) && n.r.suspect_dirty && n.r.gross_mask == 0x04u, "d70: the latch bit marks it again");
}

// Item 2: a REFUSED (IMPLAUSIBLE, |dT| over the hard limit) high-side look is the grossest fault and counts as a gross look, through the same
// 2-distinct-looks rule; the apply itself stays refused (this function commits nothing and bumps nothing).
static void test_d70_implausible_counts_as_gross(void)
{
    tcx_t x;
    tcx_init(&x, 0.0, 0.0, 0.0);
    x.f[2] = wi_implausible((double)WITNESS_DT_HARD_C + 20.0); // zone 2 reads far high: refused
    const uint32_t seq0 = x.r.seq;
    TEST_CHECK(witness_rec_note_implausible(&x.r, x.p, x.n_z, x.l_z) && x.r.gross_cnt[2] == 1u && x.r.warn_mask == 0x04u && x.r.gross_mask == 0u,
               "d70: ONE refused high-side look counts once and warns");
    TEST_CHECK(x.r.seq == seq0 && x.r.odd_mask == 0u, "d70: nothing committed, the trims see no latch");
    TEST_CHECK(!witness_rec_note_implausible(&x.r, x.p, x.n_z, x.l_z) && x.r.gross_cnt[2] == 1u, "d70: the same refusal again at once is the same look");
    tcx_later(&x, 10);
    TEST_CHECK(witness_rec_note_implausible(&x.r, x.p, x.n_z, x.l_z) && x.r.gross_mask == 0x04u, "d70: a second one 10 min later latches the zone");
    // an accepted gross look and a refused one are two distinct looks
    tcx_t m;
    tcx_init(&m, 0.0, 0.0, 40.0);
    tcx_eval(&m);
    TEST_CHECK(tcx_commit(&m) && m.r.gross_cnt[2] == 1u, "d70 fixture: an accepted gross look");
    tcx_later(&m, 10);
    m.f[2] = wi_implausible((double)WITNESS_DT_HARD_C + 5.0);
    TEST_CHECK(witness_rec_note_implausible(&m.r, m.p, m.n_z, m.l_z) && m.r.gross_mask == 0x04u, "d70: accepted + refused high-side looks latch together");
    // the LOW side (reads low) never counts
    tcx_t lo;
    tcx_init(&lo, 0.0, 0.0, 0.0);
    lo.f[2] = wi_implausible(-(double)WITNESS_DT_HARD_C - 20.0);
    TEST_CHECK(!witness_rec_note_implausible(&lo.r, lo.p, lo.n_z, lo.l_z) && lo.r.gross_cnt[2] == 0u && lo.r.warn_mask == 0u, "d70: an implausible look on the low side counts nothing");
    // two refused zones in one look: the neighbours are not OK, nobody is blamed
    tcx_t two;
    tcx_init(&two, 0.0, 0.0, 0.0);
    two.f[1] = wi_implausible((double)WITNESS_DT_HARD_C + 20.0);
    two.f[2] = wi_implausible((double)WITNESS_DT_HARD_C + 20.0);
    TEST_CHECK(!witness_rec_note_implausible(&two.r, two.p, two.n_z, two.l_z) && two.r.gross_mask == 0u && two.r.warn_mask == 0u, "d70: two refused zones in one look count nothing");
    // a neighbour with another refusal status (not OK, not implausible) blocks the count too
    tcx_t nb;
    tcx_init(&nb, 0.0, 0.0, 0.0);
    nb.f[2] = wi_implausible((double)WITNESS_DT_HARD_C + 20.0);
    nb.f[1].status = WITNESS_INF_CONTRADICTION;
    TEST_CHECK(!witness_rec_note_implausible(&nb.r, nb.p, nb.n_z, nb.l_z) && nb.r.warn_mask == 0u, "d70: a contradictory neighbour means the look is not trusted");
    // a refused dT just under the hard limit is an ordinary (accepted-path) look, not an implausible one
    tcx_t ok;
    tcx_init(&ok, 0.0, 0.0, 0.0);
    ok.f[2] = wi_implausible((double)WITNESS_DT_HARD_C);
    TEST_CHECK(!witness_rec_note_implausible(&ok.r, ok.p, ok.n_z, ok.l_z) && ok.r.gross_cnt[2] == 0u, "d70: dT exactly at the hard limit is not over it");
}

// MED-1: the commit trusts nothing the caller computed: a fresh token, the record recomputes the rest
static void test_wp7c_commit_freshness(void)
{
    tcx_t x;
    tcx_init(&x, 0.0, 0.0, 12.0);
    TEST_CHECK(!witness_rec_tc_commit(&x.r, 0u, x.p, x.n_z, x.l_z), "wp7c med1: a commit before any eval (token 0) is refused");
    TEST_CHECK(!witness_rec_tc_commit(&x.r, witness_rec_tc_token(&x.r) ^ 1u, x.p, x.n_z, x.l_z) && x.r.odd_mask == 0u && !x.r.tc_seen, "wp7c med1: a forged token is refused and changes nothing");
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x) && x.r.odd_mask == 0x04u, "wp7c med1: the fresh commit latches (recomputed by the record from inf)");
    TEST_CHECK(!tcx_commit(&x), "wp7c med1: a duplicate commit of the same look is refused");
    // an older look after a newer one: two looks evaluated, the newer committed first
    tcx_t y;
    tcx_init(&y, 0.0, 0.0, 12.0);
    tcx_eval(&y);
    const uint32_t older = y.tok;
    y.f[2] = wi_bent(0.0);
    tcx_eval(&y);
    TEST_CHECK(tcx_commit(&y) && y.r.odd_mask == 0u, "wp7c med1: the newer (healthy) look commits");
    TEST_CHECK(!witness_rec_tc_commit(&y.r, older, y.p, y.n_z, y.l_z), "wp7c med1: the older look's token is refused afterwards");
    // stale gen (Change sets) and a re-setup
    tcx_t g;
    tcx_init(&g, 0.0, 0.0, 12.0);
    tcx_eval(&g);
    const int cones[WITNESS_SET_CONES] = {ridx("5"), ridx("6"), ridx("7")};
    TEST_CHECK(witness_rec_freeze_cone_set(&g.r, cones, 1) == WITNESS_FREEZE_OK, "wp7c med1 fixture: freeze");
    TEST_CHECK(!tcx_commit(&g) && g.r.odd_mask == 0u, "wp7c med1: a commit after a gen bump is refused");
    tcx_t s2;
    tcx_init(&s2, 0.0, 0.0, 12.0);
    tcx_eval(&s2);
    const double lz0[WITNESS_REC_ZONES] = {0.0, 0.0, 0.0, 0.0};
    witness_rec_setup(&s2.r, 2, 10, 1222.0f, true, 0x07, lz0); // re-setup bumps seq and gen
    TEST_CHECK(!tcx_commit(&s2), "wp7c med1: a commit after a re-setup is refused");
    // a new run
    tcx_t n;
    tcx_init(&n, 0.0, 0.0, 12.0);
    tcx_eval(&n);
    witness_rec_reset(&n.r, false, 1);
    TEST_CHECK(!tcx_commit(&n) && !n.r.tc_seen, "wp7c med1: a commit after a new run is refused (no setup)");
    // garbage cannot be latched: the record recomputes from inf, so a healthy inf never latches whatever the caller evaluated before
    tcx_t q;
    tcx_init(&q, 0.0, 0.0, 12.0);
    tcx_eval(&q); // flagged ctl output in the caller's hands
    q.f[2] = wi_bent(0.0); // but the inference committed is healthy
    TEST_CHECK(tcx_commit(&q) && q.r.odd_mask == 0u, "wp7c med1: the record recomputes the control output from the inference it commits");
}

static void test_wp7c_commit_look_atomic(void)
{
    tcx_t x;
    tcx_init(&x, 0.0, 0.0, 12.0);
    uint32_t zt[WITNESS_REC_ZONES];
    for (int z = 0; z < WITNESS_REC_ZONES; z++) zt[z] = witness_rec_zone_token(&x.r, z);
    tcx_eval(&x);
    double lt[WITNESS_REC_ZONES];
    bool fu[WITNESS_REC_ZONES];
    // bad zone token: nothing is stored at all (no zone commit, no latch)
    uint32_t bad[WITNESS_REC_ZONES];
    memcpy(bad, zt, sizeof bad);
    bad[1] ^= 1u;
    TEST_CHECK(!witness_rec_commit_look(&x.r, x.tok, bad, x.p, x.n_z, x.l_z, lt, fu) && !x.r.z[0].observed && !x.r.z[2].observed && x.r.odd_mask == 0u && !x.r.tc_seen,
               "wp7c med1: commit_look with one stale zone token commits nothing");
    TEST_CHECK(!witness_rec_commit_look(&x.r, 0u, zt, x.p, x.n_z, x.l_z, lt, fu) && !x.r.z[0].observed, "wp7c med1: commit_look before eval is refused, no zone commits");
    TEST_CHECK(!witness_rec_commit_look(&x.r, x.tok ^ 1u, zt, x.p, x.n_z, x.l_z, lt, fu) && !x.r.z[2].observed, "wp7c med1: commit_look with a stale tc token commits no zone");
    witness_inference_t refused = x.f[1];
    refused.status = WITNESS_INF_ORDER;
    const witness_inference_t *pr[WITNESS_REC_ZONES] = {&x.f[0], &refused, &x.f[2], NULL};
    TEST_CHECK(!witness_rec_commit_look(&x.r, x.tok, zt, pr, x.n_z, x.l_z, lt, fu) && !x.r.z[0].observed, "wp7c med1: a refused inference in the look commits nothing");
    TEST_CHECK(witness_rec_commit_look(&x.r, x.tok, zt, x.p, x.n_z, x.l_z, lt, fu), "wp7c med1: the fresh look commits");
    TEST_CHECK(x.r.z[0].observed && x.r.z[1].observed && x.r.z[2].observed && x.r.odd_mask == 0x04u && x.r.tc_seen, "wp7c med1: zones committed first, then the tc latch");
    TEST_CHECK(!witness_rec_commit_look(&x.r, x.tok, zt, x.p, x.n_z, x.l_z, lt, fu), "wp7c med1: committing the same look twice is refused");
}

// LOW-2: a re-setup that unplaces a zone clears its behind latch with the rest of the zone
static void test_wp7c_resetup_clears_latch(void)
{
    tcx_t x;
    tcx_init(&x, 0.0, 0.0, 12.0);
    tcx_eval(&x);
    tcx_commit(&x);
    TEST_CHECK(x.r.odd_mask != 0u, "wp7c low2 fixture: latched");
    const unsigned before = x.r.odd_mask;
    const double lz0[WITNESS_REC_ZONES] = {0.0, 0.0, 0.0, 0.0};
    const int dz = 2; // the latched zone
    witness_rec_setup(&x.r, 2, 10, 1222.0f, true, (uint8_t)(0x07u & ~(1u << dz)), lz0);
    TEST_CHECK((x.r.odd_mask & (1u << dz)) == 0u && (x.r.odd_mask == (before & ~(1u << dz))), "wp7c low2: an unplaced zone's latch is cleared, the others stay");
    // re-placing it later starts clean
    witness_rec_setup(&x.r, 2, 10, 1222.0f, true, 0x07, lz0);
    TEST_CHECK((x.r.odd_mask & (1u << dz)) == 0u, "wp7c low2: a re-placed zone starts without its old latch");
}

// LOW-5: one item per direction per zone, the look's own excess apart from the learned one
static void test_wp7c_items_per_direction(void)
{
    tcx_t x;
    tcx_init(&x, -12.0, 0.0, 0.0); // zone 0 AHEAD by 12
    for (int z = 0; z < 3; z++) x.n_z[z] = 3;
    x.l_z[0] = 40.0; // and learned 40 C behind the learned median
    tcx_eval(&x);
    TEST_CHECK(tcx_commit(&x), "wp7c low5 fixture: commit");
    witness_tc_item_t it[WITNESS_REC_TC_ITEMS];
    const int n = witness_rec_tc_items(&x.r.tc_run, it, WITNESS_REC_TC_ITEMS);
    TEST_CHECK(n == 2 && it[0].zone == 0 && it[0].reason == WITNESS_TC_ITEM_LEARNED_BEHIND && fabsf(it[0].excess_c - 40.0f) < 1e-3f, "wp7c low5: the learned item carries the learned excess");
    TEST_CHECK(it[1].zone == 0 && it[1].reason == WITNESS_TC_ITEM_AHEAD && fabsf(it[1].excess_c - 12.0f) < 1e-3f, "wp7c low5: the AHEAD warning is not dropped by the learned one and shows the look's own excess");
    TEST_CHECK(fabsf(x.r.tc_run.ahead_c[0] - 12.0f) < 1e-3f && x.r.tc_run.behind_c[0] == 0.0f, "wp7c low5: a learned excess never enters the look's own excess");
    // a behind look beside a learned behind: the look's reason is the behind-side item
    tcx_t y;
    tcx_init(&y, 0.0, 0.0, 12.0);
    for (int z = 0; z < 3; z++) y.n_z[z] = 3;
    y.l_z[2] = 40.0;
    tcx_eval(&y);
    tcx_commit(&y);
    const int m = witness_rec_tc_items(&y.r.tc_run, it, WITNESS_REC_TC_ITEMS);
    TEST_CHECK(m == 1 && it[0].reason == WITNESS_TC_ITEM_BEHIND && fabsf(it[0].excess_c - 12.0f) < 1e-3f, "wp7c low5: behind side shows the look's own 12 C, not the learned 40 C");
    TEST_CHECK(WITNESS_REC_TC_ITEMS >= 2 * WITNESS_REC_ZONES, "wp7c low5: the item array holds one per direction for every zone");
}

static void test_wp9_set_lz0(void)
{
    TEST_SECTION("WP9: witness_rec_set_lz0");
    witness_record_t r;
    fresh(&r, 0x03);
    const uint32_t seq0 = r.seq;
    TEST_CHECK(witness_rec_set_lz0(&r, 1, 4.5), "set_lz0 accepted for a placed zone");
    TEST_CHECK(r.z[1].lz0 == 4.5 && r.seq != seq0, "lz0 stored, seq bumped");
    TEST_CHECK(!witness_rec_set_lz0(&r, 7, 1.0) && !witness_rec_set_lz0(&r, -1, 1.0), "bad zone refused");
    TEST_CHECK(!witness_rec_set_lz0(&r, 0, (double)NAN), "non-finite refused");
    TEST_CHECK(witness_rec_set_lz0(&r, 1, 0.0) && r.z[1].lz0 == 0.0, "reset to 0");
}

// WP11: the ramp / late look latch. A record set up at the peak with the origin plateau hold given; the executor feeds the live inputs each tick.
static void wp11_arm(witness_record_t *r, int plateau_hold)
{
    const double lz0[WITNESS_REC_ZONES] = {0.0, 0.0, 0.0, 0.0};
    witness_rec_reset(r, false, 0);
    witness_rec_set_origin_peak(r, plateau_hold, 1222.0f);
    witness_rec_set_origin_plateau_hold(r, plateau_hold);
    witness_rec_setup(r, 2, plateau_hold, 1222.0f, true, 0x01, lz0);
}

static witness_look_in_t wp11_in(double sp, double rate)
{
    witness_look_in_t in = {true, false, 1222.0, rate, sp, NAN, 0u};
    return in;
}

static void wp11_look(witness_record_t *r)
{
    witness_inference_t inf;
    const uint16_t before = r->look_count;
    look(r, 0, 10.0, 10.0, &inf, NULL);
    TEST_CHECK(r->look_count == (uint16_t)(before + 1), "wp11: a look commits and counts");
}

static void test_wp11_look_due(void)
{
    witness_record_t r;
    witness_look_in_t in;
    // hold-0 origin, 100 C/h: ramp due at 1222 - 50 = 1172, late due at 1222 - 16.67 = 1205.33
    wp11_arm(&r, 0);
    in = wp11_in(1100.0, 100.0);
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE, "wp11: far from the peak nothing is due");
    TEST_CHECK(fabs(witness_rec_look_eta_min(&r, &in) - 43.2) < 1e-9, "wp11: eta to the ramp look at 100 C/h from 1100 C is (1172 - 1100) / 100 h = 43.2 min");
    in = wp11_in(1172.0, 100.0);
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_RAMP && witness_rec_look_eta_min(&r, &in) == 0.0, "wp11: the ramp look is due 30 min before the peak");
    // pause / resume: the same live inputs give the same answer, nothing is clocked
    for (int i = 0; i < 100; i++) witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_RAMP, "wp11: pause-proof: re-evaluating at the same setpoint changes nothing");
    in = wp11_in(1206.0, 100.0);
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_LATE, "wp11: the late look (hold 0 origin) supersedes the ramp look 10 min before the peak");
    wp11_look(&r);
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE && r.ramp_look_done && r.late_look_done, "wp11: a look after it was due clears it and it never re-prompts");
    for (int i = 0; i < 10; i++) witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE && isnan(witness_rec_look_eta_min(&r, &in)), "wp11: no re-prompt after the look, nothing pending");
    // a ramp look taken, the late look still comes
    wp11_arm(&r, 0);
    in = wp11_in(1175.0, 100.0);
    witness_rec_look_due_tick(&r, &in);
    wp11_look(&r);
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE && r.ramp_look_done && !r.late_look_done, "wp11: the ramp look taken, the late look not yet done");
    TEST_CHECK(fabs(witness_rec_look_eta_min(&r, &in) - (1205.0 + 1.0 / 3.0 - 1175.0) / 100.0 * 60.0) < 1e-6, "wp11: eta now counts to the late look");
    in = wp11_in(1206.0, 100.0);
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_LATE, "wp11: the late look follows the ramp look");
    // a look made BEFORE the look became due does not count (look_count at latch time)
    in = wp11_in(1200.0, 100.0);
    wp11_arm(&r, 0);
    wp11_look(&r);
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_RAMP, "wp11: an earlier look does not satisfy a look that became due later");
    // past the peak: cleared
    witness_look_in_t past = in;
    past.in_peak_ramp = false;
    past.past_peak = true;
    witness_rec_look_due_tick(&r, &past);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE, "wp11: looks are refused after the peak: the prompt clears");
    // non-zero hold never gets a late look; plateau sum 10 (e.g. 1222 hold 10 then 1222 hold 0) is not hold 0
    wp11_arm(&r, 10);
    in = wp11_in(1220.0, 100.0);
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_RAMP, "wp11: a hold origin gets the ramp look only");
    wp11_look(&r);
    witness_rec_look_due_tick(&r, &in);
    in = wp11_in(1222.0, 100.0);
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE && isnan(witness_rec_look_eta_min(&r, &in)), "wp11: a hold origin never gets a late look");
    // the working copy's dwell (a ramp-look correction) is not what decides: the origin is
    wp11_arm(&r, 0);
    r.scheduled_dwell_min = 0;
    r.added_min = 40;
    in = wp11_in(1206.0, 100.0);
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_LATE, "wp11: a raised dwell does not cancel the late look of a hold-0 origin");
    // unknown origin plateau (never captured): no late look
    witness_rec_reset(&r, false, 0);
    witness_rec_set_origin_peak(&r, 0, 1222.0f);
    {
        const double lz0[WITNESS_REC_ZONES] = {0.0, 0.0, 0.0, 0.0};
        witness_rec_setup(&r, 2, 0, 1222.0f, true, 0x01, lz0);
    }
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_RAMP, "wp11: no captured plateau hold: ramp look only (the late look needs a known hold 0)");
    // rate 0 (step), RECORD level only: the thresholds given an evaluation window (in_peak_ramp true). Whether production OPENS that window for a
    // step peak is the executor's job and is driven through the real tick loop in test_profile_executor_prestart.c (test_wp11_step_peak_real_stepping).
    wp11_arm(&r, 0);
    witness_look_in_t st0 = {true, false, 1222.0, 0.0, 1222.0, 1150.0, 0u, true};
    witness_rec_look_due_tick(&r, &st0);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE, "wp11: step peak: the setpoint is already the peak, the zone at 1150 is not within 30 min (1192) of it");
    st0.zone_c = 1193.0;
    witness_rec_look_due_tick(&r, &st0);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_RAMP, "wp11: step peak: the ramp look at the zone temperature >= 1192");
    st0.zone_c = 1212.0;
    witness_rec_look_due_tick(&r, &st0);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_LATE, "wp11: step peak: the late look at the zone temperature >= 1212");
    // WP11 / decision 69: the follow-up look, from the record's clock (last look + 10 min), not from any page
    wp11_arm(&r, 10);
    r.fu_armed = true;
    r.fu_due_at_s = 1000u + 600u;
    witness_look_in_t fi = {false, false, 1222.0, 100.0, 500.0, NAN, 1000u};
    witness_rec_look_due_tick(&r, &fi);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE && fabs(witness_rec_look_eta_min(&r, &fi) - 10.0) < 1e-9, "wp11 fu: not yet due, eta 10 min");
    fi.now_s = 1599u;
    witness_rec_look_due_tick(&r, &fi);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE, "wp11 fu: one second early is not due");
    fi.now_s = 1600u;
    witness_rec_look_due_tick(&r, &fi);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_FOLLOWUP && witness_rec_look_eta_min(&r, &fi) == 0.0, "wp11 fu: due at last look + 10 min");
    fi.now_s = 99999u;
    for (int i = 0; i < 5; i++) witness_rec_look_due_tick(&r, &fi);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_FOLLOWUP && !r.fu_armed, "wp11 fu: latched, one prompt");
    wp11_look(&r);
    witness_rec_look_due_tick(&r, &fi);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE && !r.ramp_look_done && !r.fu_armed, "wp11 fu: the look clears it; it neither re-prompts nor counts as the ramp look");
    r.fu_armed = true;
    r.fu_due_at_s = 0u;
    fi.past_peak = true;
    witness_rec_look_due_tick(&r, &fi);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE && !r.fu_armed, "wp11 fu: past the peak the follow-up is dropped (looks are refused)");
    // MED-3: a latched follow-up is superseded by the ramp look (keeping look_due_at): ONE look answers both, and nothing re-prompts after it
    wp11_arm(&r, 10);
    r.fu_armed = true;
    r.fu_due_at_s = 100u;
    {
        witness_look_in_t sf = {false, false, 1222.0, 100.0, 500.0, NAN, 200u};
        witness_rec_look_due_tick(&r, &sf);
        TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_FOLLOWUP, "wp11 med3: the follow-up is latched first");
        sf.in_peak_ramp = true;
        sf.sp_c = 1180.0;
        witness_rec_look_due_tick(&r, &sf);
        TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_RAMP, "wp11 med3: the ramp look supersedes a latched follow-up");
        wp11_look(&r);
        witness_rec_look_due_tick(&r, &sf);
        TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE && r.ramp_look_done, "wp11 med3: the look that answered it also was the ramp look: not prompted again right after looking");
        for (int i = 0; i < 5; i++) witness_rec_look_due_tick(&r, &sf);
        TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE, "wp11 med3: no second prompt");
    }
    // MED-2: a run end clears the latch and the pending follow-up; the eta is unknown
    wp11_arm(&r, 0);
    in = wp11_in(1206.0, 100.0);
    witness_rec_look_due_tick(&r, &in);
    r.fu_armed = true;
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_LATE && r.look_eta_min == 0, "wp11 med2: due now with eta 0 stored by the tick");
    witness_rec_look_clear(&r);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE && !r.fu_armed && r.look_eta_min == -1, "wp11 med2: the clear drops the due, the pending follow-up and the eta");
    // LOW-6/7: the tick stores the eta (int16) itself; before a set is placed it is unknown
    wp11_arm(&r, 0);
    in = wp11_in(1100.0, 100.0);
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_eta_min == 44, "wp11: the tick stores ceil(43.2) = 44 min");
    // the step peak note: hold 0, step, stretch off only
    wp11_arm(&r, 0);
    {
        witness_look_in_t sn = {true, false, 1222.0, 0.0, 1222.0, 100.0, 0u, false};
        witness_rec_look_due_tick(&r, &sn);
        TEST_CHECK(r.look_note == WITNESS_LOOK_NOTE_STEP_NO_HOLD, "wp11: hold-0 step with stretch off: the note");
        sn.gate_can_wait = true;
        witness_rec_look_due_tick(&r, &sn);
        TEST_CHECK(r.look_note == WITNESS_LOOK_NOTE_NONE, "wp11: with stretch on there is a window: no note");
        sn.gate_can_wait = false;
        sn.rate_c_per_h = 100.0;
        witness_rec_look_due_tick(&r, &sn);
        TEST_CHECK(r.look_note == WITNESS_LOOK_NOTE_NONE, "wp11: a ramping peak: no note");
        wp11_arm(&r, 10);
        sn.rate_c_per_h = 0.0;
        witness_rec_look_due_tick(&r, &sn);
        TEST_CHECK(r.look_note == WITNESS_LOOK_NOTE_NONE, "wp11: a step with a hold: no note");
    }
    // no setup (no set placed): nothing
    witness_rec_reset(&r, false, 0);
    witness_rec_set_origin_plateau_hold(&r, 0);
    witness_rec_look_due_tick(&r, &in);
    TEST_CHECK(r.look_due == WITNESS_LOOK_DUE_NONE && isnan(witness_rec_look_eta_min(&r, &in)), "wp11: no set placed: nothing is due");
}

void run_test_witness_record(void)
{
    TEST_SECTION("witness_record (WP7a)");
    test_hot_start();
    test_intervals_feed_infer();
    test_look_again_not_recorded();
    test_replaced_prev_restart();
    test_dt_cap_every_zone();
    test_has_learned();
    test_scheduled_dwell_and_headroom();
    test_has_scheduled_dwell_zero_hold();
    test_wp11_look_due();
    test_single_learned_start();
    test_setup_keeps_observations();
    test_headroom_seed_and_freeze();
    test_learned_start_token();
    test_commit_staleness_and_status();
    test_hot_start_frozen_after_setup();
    test_snapshot();
    TEST_SECTION("witness_record (WP7b)");
    test_anchor_commit();
    test_anchor_cold_and_dt();
    test_event_arg_dwell();
    test_anchor_refusals();
    test_anchor_infer_token();
    test_pinned_zone();
    test_net_min_and_cone_set();
    test_event_notes();
    test_limited_by_names();
    test_snapshot_wp7b();
    TEST_SECTION("witness_record (WP7c)");
    test_wp7c_a_no_learned_in_control();
    test_wp7c_b_latch();
    test_wp7c_kind_per_apply();
    test_wp7c_c_lb_only();
    test_wp7c_ahead_and_step();
    test_wp7c_summary_and_items();
    test_wp7c_commit_freshness();
    test_wp7c_commit_look_atomic();
    test_wp7c_resetup_clears_latch();
    test_wp7c_items_per_direction();
    test_wp9_set_lz0();
    test_wp7c_followup_look();
    test_wp7c_followup_differ_and_replace();
    test_d70_gross_latch_thresholds();
    test_d70_implausible_counts_as_gross();
}
