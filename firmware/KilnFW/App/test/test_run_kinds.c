// Host tests for control/run_kinds.h: the run-length list of what a firing did (COOLING M1).
#include <stdio.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/control/run_kinds.h"

void run_test_run_kinds(void)
{
    TEST_SECTION("run_kinds -- merge equal neighbours, whole seconds with a carry, 32 entries with the oldest pair merged, JSON");
    runk_list_t l;
    runk_clear(&l);
    char js[RUNK_JSON_MAX];
    TEST_CHECK(runk_json(&l, js, sizeof js) == 2 && strcmp(js, "[]") == 0, "empty list: []");
    for (int i = 0; i < 100; i++) runk_add(&l, RUNK_HEAT, 1000u);
    TEST_CHECK(l.n == 1 && l.e[0].kind == RUNK_HEAT && l.e[0].s == 100u, "equal kinds in a row are ONE entry");
    for (int i = 0; i < 50; i++) runk_add(&l, RUNK_HOLD, 1000u);
    for (int i = 0; i < 25; i++) runk_add(&l, RUNK_COOL, 1000u);
    for (int i = 0; i < 10; i++) runk_add(&l, RUNK_HOLD, 1000u);
    TEST_CHECK(l.n == 4 && l.e[0].s == 100u && l.e[1].s == 50u && l.e[2].s == 25u && l.e[3].s == 10u && l.e[3].kind == RUNK_HOLD, "kinds that differ stay separate");
    TEST_CHECK(runk_json(&l, js, sizeof js) > 0 && strcmp(js, "[0,100,1,50,2,25,1,10]") == 0, "JSON is a flat [kind,seconds,...] array");
    TEST_CHECK(runk_total_s(&l) == 185u, "total");
    /* sub-second ticks: 0.4 s ten times is 4 s, nothing lost */
    runk_clear(&l);
    for (int i = 0; i < 10; i++) runk_add(&l, RUNK_HEAT, 400u);
    TEST_CHECK(l.n == 1 && l.e[0].s == 4u && l.rem_ms == 0u, "ten 400 ms ticks make 4 s");
    /* a kind change inside the carry: the whole seconds go to the kind of the tick that completed them */
    runk_clear(&l);
    runk_add(&l, RUNK_HEAT, 600u);
    runk_add(&l, RUNK_HOLD, 600u);
    TEST_CHECK(l.n == 1 && l.e[0].kind == RUNK_HOLD && l.e[0].s == 1u && l.rem_ms == 200u, "the carry is kept across kinds");
    /* 32 entries: 100 alternations never overflow; the recent part stays exact and the total is conserved */
    runk_clear(&l);
    uint32_t total = 0;
    for (int i = 0; i < 100; i++) {
        runk_add(&l, (i % 2) ? RUNK_HOLD : RUNK_HEAT, (uint32_t)(10 + i) * 1000u);
        total += (uint32_t)(10 + i);
    }
    TEST_CHECK(l.n <= RUNK_MAX && runk_total_s(&l) == total, "100 alternating kinds: at most 32 entries and not one second lost");
    TEST_CHECK(l.e[l.n - 1].s == 109u && l.e[l.n - 2].s == 108u, "the newest entries are exact (only the oldest pair is merged)");
    TEST_CHECK(l.e[0].s > 109u, "the oldest entry is the merged one");
    /* a merged oldest pair that equals its new neighbour is merged again (consecutive equal kinds never stay apart) */
    for (unsigned i = 1; i < l.n; i++) {
        if (l.e[i].kind == l.e[i - 1].kind) { TEST_CHECK(0, "no two neighbours of the same kind"); break; }
    }
    runk_clear(&l);
    for (unsigned i = 0; i < RUNK_MAX; i++) runk_add(&l, (i % 3 == 0) ? RUNK_HEAT : ((i % 3 == 1) ? RUNK_HOLD : RUNK_COOL), 1000u * (i + 1u));
    TEST_CHECK(l.n == RUNK_MAX, "exactly full");
    runk_add(&l, RUNK_COOL, 5000u);
    TEST_CHECK(l.n == RUNK_MAX && l.e[0].kind == RUNK_HOLD && l.e[0].s == 3u && runk_total_s(&l) == 528u + 5u, "one more kind at 32 entries: the oldest pair (1 s heat + 2 s hold) became one hold of 3 s");
    /* resume after a restart */
    runk_mark_unknown(&l);
    TEST_CHECK(l.n == 1 && l.e[0].kind == RUNK_UNKNOWN && l.e[0].s == 0u, "a resumed run starts with one unknown entry");
    runk_add(&l, RUNK_HEAT, 3000u);
    TEST_CHECK(l.n == 2 && runk_json(&l, js, sizeof js) > 0 && strcmp(js, "[3,0,0,3]") == 0, "then the run goes on");
    /* worst-case text fits */
    runk_clear(&l);
    l.n = RUNK_MAX;
    for (unsigned i = 0; i < RUNK_MAX; i++) { l.e[i].kind = (uint8_t)(i % 4u); l.e[i].s = 4294967295u; }
    TEST_CHECK(runk_json(&l, js, sizeof js) > 0 && strlen(js) < RUNK_JSON_MAX, "the worst case fits RUNK_JSON_MAX");
    char tiny[16];
    TEST_CHECK(runk_json(&l, tiny, sizeof tiny) == 0, "a buffer too small gives 0, never a truncated list");
}
