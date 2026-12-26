#include "test_common.h"
#include "../drivers/control/cone_table.h"
#include "../drivers/control/heatwork_estimator.h"
#include "heatwork_chart_points.h"

#include <math.h>
#include <string.h>

#define DT_S 10.0f

/* Index of the hottest cone down (F >= 1), -1 for none. */
static int reached_idx(const heatwork_state_t *s)
{
    int r = -1;
    for (int i = 0; i < HEATWORK_KINETICS_COUNT; i++) {
        if (s->f[i] >= 1.0) r = i;
    }
    return r;
}

/* Constant-rate ramp from 20 C to peak_c, DT_S steps. */
static void ramp(heatwork_state_t *s, float peak_c, float rate_c_hr)
{
    float t = 20.0f;
    const float step = rate_c_hr / 3600.0f * DT_S;
    while (t < peak_c) {
        heatwork_accumulate(s, t, true, DT_S, true);
        t += step;
    }
}

/* Temperature at which cone idx first goes down in a constant-rate firing. */
static float temp_when_down(int idx, float rate_c_hr)
{
    heatwork_state_t s;
    heatwork_reset(&s);
    float t = 20.0f;
    const float step = rate_c_hr / 3600.0f * DT_S;
    while (t < 1500.0f) {
        heatwork_accumulate(&s, t, true, DT_S, true);
        if (s.f[idx] >= 1.0) return t;
        t += step;
    }
    return -1.0f;
}

static int idx_of_label(const char *label)
{
    for (int i = 0; i < cone_table_count(); i++) {
        if (label && strcmp(cone_table_get(i)->cone_label, label) == 0) return i;
    }
    return -1;
}

void run_test_heatwork_estimator(void)
{
    TEST_SECTION("heatwork_estimator");
    TEST_CHECK(cone_table_count() == HEATWORK_KINETICS_COUNT, "kinetics table has one row per cone_table entry");
    float t6 = 0.0f;
    cone_table_temp_c_for_cone("6", &t6);

    /* 1. Every chart point (cone x rate): constant-rate firing from 20 C reaches the cone within 5 C. */
    {
        int bad = 0;
        float worst = 0.0f;
        for (int i = 0; i < HEATWORK_CHART_POINT_COUNT; i++) {
            const float got = temp_when_down(HEATWORK_CHART_POINTS[i].cone_index, HEATWORK_CHART_POINTS[i].rate_c_hr);
            const float err = fabsf(got - HEATWORK_CHART_POINTS[i].temp_c);
            if (err > worst) worst = err;
            if (!(err <= 5.0f)) {
                bad++;
                printf("   chart point %d (cone %s, %.0f C/hr): got %.1f want %.1f\n", i,
                       cone_table_get(HEATWORK_CHART_POINTS[i].cone_index)->cone_label,
                       HEATWORK_CHART_POINTS[i].rate_c_hr, got, HEATWORK_CHART_POINTS[i].temp_c);
            }
        }
        TEST_CHECK(HEATWORK_CHART_POINT_COUNT == 111, "chart has 111 points (38 cones x 3 rates, 022-020 lack 27 F/hr)");
        TEST_CHECK(bad == 0, "all chart points within 5 C of the chart");
        TEST_CHECK(worst < 5.0f, "worst chart error stays under 5 C");
    }

    /* 60 C/hr ramp to cone 6: reports cone 6 (or 5HALF just under), pct near 100. */
    {
        heatwork_state_t s;
        heatwork_report_t r;
        heatwork_reset(&s);
        ramp(&s, t6 + 3.0f, 60.0f);
        heatwork_report(&s, t6, &r);
        TEST_CHECK(r.valid && r.cone != NULL && strcmp(r.cone, "6") == 0, "60 C/hr to cone 6: cone 6 reached");
        TEST_CHECK(r.has_target && strcmp(r.target_cone, "6") == 0, "target cone is 6");
        TEST_CHECK(r.pct >= 90.0f && r.pct <= 100.0f, "pct near 100 at the target");
        TEST_CHECK(r.eq_valid && r.eq_c > t6 && r.eq_c < t6 + 40.0f, "eq_c aims at the cone above (7)");
    }

    /* eq_c closed form: just under cone 7, the cone above is cone 7, eq_c ~ its chart temp. */
    {
        heatwork_state_t s;
        heatwork_report_t r;
        float t7 = 0.0f;
        cone_table_temp_c_for_cone("7", &t7);
        heatwork_reset(&s);
        ramp(&s, t7 - 8.0f, 60.0f);
        heatwork_report(&s, t7, &r);
        TEST_CHECK(r.cone != NULL && strcmp(r.cone, "6") == 0 && r.eq_valid, "8 C under cone 7: cone 6, eq valid");
        TEST_CHECK_NEAR(r.eq_c, t7 - 8.0f, 6.0, "eq_c within 6 C of the 60 C/hr peak that gives the same work");
    }

    /* next_cone/next_pct: the cone after the one reached, and the progress towards it. */
    {
        heatwork_state_t s;
        heatwork_report_t r;
        float t7 = 0.0f;
        cone_table_temp_c_for_cone("7", &t7);
        heatwork_reset(&s);
        ramp(&s, t7 - 8.0f, 60.0f);
        heatwork_report(&s, t7, &r);
        TEST_CHECK(r.cone != NULL && strcmp(r.cone, "6") == 0 && r.next_cone != NULL && strcmp(r.next_cone, "7") == 0,
                   "8 C under cone 7: reached cone 6, next cone 7");
        TEST_CHECK(r.next_pct > 50.0f && r.next_pct < 100.0f, "next_pct is the partial progress towards cone 7");
        TEST_CHECK(r.has_target && strcmp(r.target_cone, "7") == 0 && r.pct == r.next_pct, "when the target is the next cone, pct equals next_pct");
        TEST_CHECK_NEAR(r.next_pct * 10.0f, floorf(r.next_pct * 10.0f + 0.5f), 1e-3, "next_pct has one decimal");
        /* L6: just under the next cone must not round up to 100 % (next_pct and the pct of a target that is the next cone). */
        {
            heatwork_state_t q;
            heatwork_report_t rq;
            heatwork_reset(&q);
            q.seen = true;
            int base = 5;
            for (int i = 0; i <= base; i++) q.f[i] = 1.0;
            q.f[base + 1] = 0.99996;
            float tn = 0.0f;
            cone_table_temp_c_for_cone(cone_table_get(base + 1)->cone_label, &tn);
            heatwork_report(&q, tn, &rq);
            TEST_CHECK(rq.next_cone != NULL && rq.next_pct == 99.9f, "next_pct 99.996 % is capped at 99.9, never 100 before the cone is reached");
            TEST_CHECK(rq.has_target && rq.pct == 99.9f, "pct of a not yet reached target cone is capped at 99.9 too");
        }
        /* A half cone below the next whole cone: the next cone after a half cone is the whole cone above it. */
        int hi = -1;
        for (int i = 0; i < cone_table_count(); i++) if (strcmp(cone_table_get(i)->cone_label, "05HALF") == 0) hi = i;
        TEST_CHECK(hi >= 0 && hi + 1 < cone_table_count(), "table has 05HALF with a cone above it");
        heatwork_reset(&s);
        float t5h = 0.0f;
        cone_table_temp_c_for_cone("05HALF", &t5h);
        ramp(&s, t5h + 2.0f, 60.0f);
        heatwork_report(&s, 0.0f, &r);
        TEST_CHECK(r.cone != NULL && r.next_cone != NULL && strcmp(r.next_cone, cone_table_get(idx_of_label(r.cone) + 1)->cone_label) == 0,
                   "next_cone is always the table entry right after cone (halves included)");
        TEST_CHECK(!r.has_target && r.next_pct >= 0.0f && r.next_pct <= 100.0f, "no target: next_pct still reported, within 0..100");
    }

    /* Before any cone is reached the next cone is the first one; after the last cone there is no next cone. */
    {
        heatwork_state_t s;
        heatwork_report_t r;
        heatwork_reset(&s);
        heatwork_accumulate(&s, 450.0f, true, 60.0f, true);
        heatwork_report(&s, 0.0f, &r);
        TEST_CHECK(r.valid && r.cone == NULL && r.next_cone != NULL && strcmp(r.next_cone, cone_table_get(0)->cone_label) == 0,
                   "no cone reached yet: next cone is the first in the table");
        TEST_CHECK(r.next_pct >= 0.0f && r.next_pct < 100.0f, "no cone reached: next_pct in 0..100");
        heatwork_reset(&s);
        for (int i = 0; i < 400; i++) heatwork_accumulate(&s, 1500.0f, true, 3600.0f, true);
        heatwork_report(&s, 0.0f, &r);
        TEST_CHECK(r.cone != NULL && strcmp(r.cone, cone_table_get(cone_table_count() - 1)->cone_label) == 0 && r.next_cone == NULL && r.next_pct == 0.0f,
                   "last cone in the table reached: next_cone NULL, next_pct 0 (JSON null)");
        heatwork_report_t blank;
        heatwork_report(NULL, 0.0f, &blank);
        TEST_CHECK(!blank.valid && blank.next_cone == NULL && blank.next_pct == 0.0f, "no state: next fields cleared");
    }

    /* 2. Hold at cone 6's temperature after a 60 C/hr ramp: reported cone advances monotonically. */
    {
        heatwork_state_t s;
        heatwork_report_t r;
        heatwork_reset(&s);
        ramp(&s, t6, 60.0f);
        heatwork_report(&s, t6, &r);
        const int start = idx_of_label(r.cone);
        int prev = start;
        int mono = 1;
        for (int i = 0; i < 4 * 360; i++) { /* 4 h */
            heatwork_accumulate(&s, t6, true, DT_S, true);
            if (i % 6 == 0) {
                heatwork_report(&s, t6, &r);
                const int now = idx_of_label(r.cone);
                if (now < prev) mono = 0;
                prev = now;
            }
        }
        TEST_CHECK(mono, "hold: reported cone never goes backwards");
        TEST_CHECK(prev > start, "4 h hold at cone 6 advances the reported cone");
    }

    /* 3. A faster ramp to the same peak reports lower-or-equal cone than a slower one. */
    {
        heatwork_state_t s15, s60, s270;
        heatwork_reset(&s15); heatwork_reset(&s60); heatwork_reset(&s270);
        ramp(&s15, t6, 15.0f);
        ramp(&s60, t6, 60.0f);
        ramp(&s270, t6, 270.0f);
        TEST_CHECK(reached_idx(&s270) <= reached_idx(&s60) && reached_idx(&s60) <= reached_idx(&s15),
                   "faster ramp reports lower-or-equal cone");
        TEST_CHECK(s270.f[idx_of_label("6")] < s60.f[idx_of_label("6")] && s60.f[idx_of_label("6")] < s15.f[idx_of_label("6")],
                   "faster ramp does less heat work for the target cone");
    }

    /* 4. Cooling tail: stops 150 C below peak; reset starts over. */
    {
        heatwork_state_t s;
        heatwork_reset(&s);
        ramp(&s, 1000.0f, 60.0f);
        const double f_peak = s.f[10];
        float t = 1000.0f;
        for (int i = 0; i < 100; i++) { /* 100 C of cooling at 1 C / 10 s */
            heatwork_accumulate(&s, t, true, DT_S, false);
            t -= 1.0f;
        }
        TEST_CHECK(!s.frozen, "still integrating 100 C below peak");
        TEST_CHECK(s.f[10] > f_peak, "cooling tail adds heat work");
        for (int i = 0; i < 100; i++) {
            heatwork_accumulate(&s, t, true, DT_S, false);
            t -= 1.0f;
        }
        TEST_CHECK(s.frozen, "frozen once 150 C below peak");
        const double f_frozen = s.f[10];
        heatwork_accumulate(&s, 1000.0f, true, 3600.0f, false);
        heatwork_accumulate(&s, 1000.0f, true, 3600.0f, true);
        TEST_CHECK(s.f[10] == f_frozen, "frozen state ignores further samples");
        heatwork_report_t r;
        heatwork_report(&s, 1000.0f, &r);
        TEST_CHECK(r.valid, "frozen value stays reportable");
        heatwork_reset(&s);
        heatwork_report(&s, 1000.0f, &r);
        TEST_CHECK(!s.frozen && s.f[10] == 0.0 && !r.valid, "reset starts over");
        ramp(&s, 800.0f, 60.0f);
        TEST_CHECK(s.f[0] > 0.0 && !s.frozen, "new firing integrates again after reset");
    }

    /* Cooling tail of a firing that never got hot freezes without work. */
    {
        heatwork_state_t s;
        heatwork_reset(&s);
        heatwork_accumulate(&s, 300.0f, true, DT_S, true);
        heatwork_accumulate(&s, 300.0f, true, DT_S, false);
        TEST_CHECK(s.frozen && !s.accum, "cold run: cooling tail freezes with no heat work");
    }

    /* 5. NaN / open-TC samples ignored; below 400 C adds nothing. */
    {
        heatwork_state_t s;
        heatwork_report_t r;
        heatwork_reset(&s);
        for (int i = 0; i < 100000; i++) heatwork_accumulate(&s, 399.0f, true, 1.0f, true);
        TEST_CHECK(!s.accum && s.f[0] == 0.0 && s.f[37] == 0.0, "below 400 C accumulates nothing");
        heatwork_accumulate(&s, NAN, true, DT_S, true);
        heatwork_accumulate(&s, INFINITY, true, DT_S, true);
        heatwork_accumulate(&s, 1000.0f, false, DT_S, true);
        heatwork_accumulate(&s, 1000.0f, true, NAN, true);
        heatwork_accumulate(&s, 1000.0f, true, -1.0f, true);
        heatwork_accumulate(&s, 1000.0f, true, 0.0f, true);
        TEST_CHECK(!s.accum && s.f[0] == 0.0, "NaN/Inf/invalid samples and bad dt are skipped");
        heatwork_accumulate(&s, 1000.0f, true, 60.0f, true);
        heatwork_accumulate(&s, NAN, true, 60.0f, true);
        heatwork_report(&s, NAN, &r);
        int finite = 1;
        for (int i = 0; i < HEATWORK_KINETICS_COUNT; i++) finite &= isfinite(s.f[i]);
        TEST_CHECK(finite && r.valid && !r.has_target && isfinite(r.pct), "NaN target: no target, finite output");
        heatwork_report(NULL, 1000.0f, &r);
        TEST_CHECK(!r.valid, "NULL state -> invalid report");
    }

    /* Warm but below cone 022: valid, no cone yet. Target below 022: none. */
    {
        heatwork_state_t s;
        heatwork_report_t r;
        heatwork_reset(&s);
        for (int i = 0; i < 600; i++) heatwork_accumulate(&s, 450.0f, true, 1.0f, true);
        heatwork_report(&s, 1000.0f, &r);
        TEST_CHECK(r.valid && r.cone == NULL, "450 C for 10 min: no cone yet");
        TEST_CHECK(r.has_target && r.pct == 0.0f, "no work yet: pct 0 against a target");
        heatwork_report(&s, 500.0f, &r);
        TEST_CHECK(!r.has_target && r.target_cone == NULL, "target below cone 022: no target");
    }

    /* pct is clamped to [0,100] and rounded to one decimal. */
    {
        heatwork_state_t s;
        heatwork_report_t r;
        heatwork_reset(&s);
        ramp(&s, 1000.0f, 60.0f);
        heatwork_report(&s, 900.0f, &r);
        TEST_CHECK(r.has_target && r.pct == 100.0f, "past a low target: pct clamped to 100");
        heatwork_reset(&s);
        ramp(&s, t6 - 15.0f, 60.0f);
        heatwork_report(&s, t6, &r);
        TEST_CHECK(r.pct > 0.0f && r.pct < 100.0f, "partway to cone 6: pct in (0,100)");
        TEST_CHECK_NEAR(r.pct * 10.0f, floorf(r.pct * 10.0f + 0.5f), 1e-3, "pct has one decimal");
        /* hold far above cone 14 stays finite and capped */
        heatwork_state_t h;
        heatwork_reset(&h);
        for (int i = 0; i < 20000; i++) heatwork_accumulate(&h, 1500.0f, true, 10.0f, true);
        heatwork_report(&h, t6, &r);
        TEST_CHECK(r.valid && r.cone != NULL && strcmp(r.cone, "14") == 0 && r.pct == 100.0f,
                   "extreme work caps at cone 14, pct 100");
    }
}
