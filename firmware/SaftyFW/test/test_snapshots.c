// Host tests for snapshots.h's pure reduction helpers -- context_reduce_zones()
// and current_any_present(). Added alongside the ROADMAP fix that wires
// safety_core_build_input() to actually read link_task's published context
// (S2/S3/S4/S10/S13 were structurally unreachable before this pass -- see
// docs/GUARD_TEST_MATRIX.md section 6). These two functions are the pure,
// host-testable half of that wiring: everything else safety_core_build_input()
// does needs FreeRTOS/pico-sdk (xTaskGetTickCount, current_task_get_snapshot,
// ...) and cannot be built on the host, so this is the free coverage that IS
// available, same "pull the pure logic out where the RTOS-shaped wrapper
// cannot be host-tested" reasoning link_frame.c's own functions already rely
// on.
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "../src/snapshots.h"
#include "kilnlink/kilnlink_context.h"
#include "kilnlink/kilnlink_version.h"
#include "../src/config_params.h"
#include "../src/config_store.h"

static context_snapshot_t empty_context(void)
{
    context_snapshot_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    return ctx;
}

static context_zone_t make_zone(uint8_t zone_index, uint8_t flags, float setpoint_c,
                                  float measured_c)
{
    context_zone_t z;
    memset(&z, 0, sizeof(z));
    z.zone_index = zone_index;
    z.flags = flags;
    z.setpoint_c = setpoint_c;
    z.measured_c = measured_c;
    return z;
}

// --- context_reduce_zones ----------------------------------------------------

static void test_reduce_zones_invalid_context(void)
{
    TEST_SECTION("context_reduce_zones -- ctx->valid == false -> zone_count 0");

    context_snapshot_t ctx = empty_context();
    ctx.valid = false;
    ctx.zone_count = 2;
    ctx.zones[0] = make_zone(0, CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID, 900.0f, 895.0f);

    uint8_t count = 0xFFu;
    float max_setpoint = -1.0f;
    float nearest = -1.0f;
    context_reduce_zones(&ctx, 900.0f, &count, &max_setpoint, &nearest, NULL);

    TEST_CHECK(count == 0u, "invalid context -> zone_count 0 regardless of wire zone_count");
    TEST_CHECK(max_setpoint == 0.0f, "invalid context -> max_setpoint_c left at 0.0f");
    TEST_CHECK(nearest == 0.0f, "invalid context -> nearest_measured_c left at 0.0f");
}

// Guard review F5: a NaN/Inf setpoint or measured in zone 0 must not poison
// the reduction (NaN would silence S2/S10).
static void test_reduce_zones_non_finite_floats_ineligible(void)
{
    TEST_SECTION("context_reduce_zones -- NaN/Inf setpoint or measured makes the zone ineligible (guard review F5)");
    const uint8_t f = CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID;
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 3;
    ctx.zones[0] = make_zone(0, f, NAN, 500.0f);
    ctx.zones[1] = make_zone(1, f, 900.0f, 880.0f);
    ctx.zones[2] = make_zone(2, f, 700.0f, NAN);
    uint8_t count = 0;
    float max_setpoint = -1.0f, nearest = -1.0f;
    context_reduce_zones(&ctx, 890.0f, &count, &max_setpoint, &nearest, NULL);
    TEST_CHECK(count == 1u, "only the fully finite zone is eligible");
    TEST_CHECK(max_setpoint == 900.0f, "NaN setpoint in zone 0 does not poison max_setpoint");
    TEST_CHECK(nearest == 880.0f, "NaN measured in zone 2 does not poison nearest_measured");

    ctx.zones[0] = make_zone(0, f, INFINITY, 500.0f);
    context_reduce_zones(&ctx, 890.0f, &count, &max_setpoint, &nearest, NULL);
    TEST_CHECK(max_setpoint == 900.0f, "+Inf setpoint in zone 0 does not silence S2");

    ctx.zone_count = 1;
    context_reduce_zones(&ctx, 890.0f, &count, &max_setpoint, &nearest, NULL);
    TEST_CHECK(count == 0u, "all zones non-finite -> zone_count 0");
}

// WP6b (docs/WITNESS_CONE.md sec 8): the ESP now sends each zone's own setpoint, so S2's threshold input is the MAX of
// unequal zone setpoints, and a +25 C trimmed zone moves it by exactly 25 C.
static void test_reduce_zones_unequal_setpoints_take_max_wp6b(void)
{
    TEST_SECTION("context_reduce_zones -- WP6b: unequal per-zone setpoints: max_setpoint is the hottest zone's own setpoint");
    const uint8_t f = CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID;
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 3;
    ctx.zones[0] = make_zone(0, f, 1200.0f, 1190.0f);
    ctx.zones[1] = make_zone(1, f, 1190.0f, 1185.0f); /* -10 C trim */
    ctx.zones[2] = make_zone(2, f, 1200.0f, 1195.0f);
    uint8_t count = 0;
    float base_max = -1.0f, nearest = -1.0f;
    context_reduce_zones(&ctx, 1195.0f, &count, &base_max, &nearest, NULL);
    TEST_CHECK(count == 3u && base_max == 1200.0f, "a -10 C zone does not lower the max below the other zones");
    ctx.zones[1] = make_zone(1, f, 1225.0f, 1190.0f); /* +25 C trim */
    float trimmed_max = -1.0f;
    context_reduce_zones(&ctx, 1195.0f, &count, &trimmed_max, &nearest, NULL);
    TEST_CHECK(trimmed_max == 1225.0f && trimmed_max - base_max == 25.0f,
               "a +25 C trimmed zone moves the S2 threshold input by exactly 25 C");
}

static void test_reduce_zones_null_context(void)
{
    TEST_SECTION("context_reduce_zones -- ctx == NULL -> zone_count 0, no crash");

    uint8_t count = 0xFFu;
    float max_setpoint = -1.0f;
    float nearest = -1.0f;
    context_reduce_zones(NULL, 500.0f, &count, &max_setpoint, &nearest, NULL);

    TEST_CHECK(count == 0u, "NULL ctx -> zone_count 0");
    TEST_CHECK(max_setpoint == 0.0f, "NULL ctx -> max_setpoint_c 0.0f");
    TEST_CHECK(nearest == 0.0f, "NULL ctx -> nearest_measured_c 0.0f");
}

static void test_reduce_zones_no_eligible_zones(void)
{
    TEST_SECTION("context_reduce_zones -- zones present but none eligible");

    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 2;
    // Zone 0: ACTIVE but not MEASURED_VALID -- ineligible.
    ctx.zones[0] = make_zone(0, CONTEXT_ZONE_FLAG_ACTIVE, 900.0f, 895.0f);
    // Zone 1: MEASURED_VALID but not ACTIVE -- ineligible.
    ctx.zones[1] = make_zone(1, CONTEXT_ZONE_FLAG_MEASURED_VALID, 800.0f, 795.0f);

    uint8_t count = 0xFFu;
    float max_setpoint = -1.0f;
    float nearest = -1.0f;
    context_reduce_zones(&ctx, 900.0f, &count, &max_setpoint, &nearest, NULL);

    TEST_CHECK(count == 0u, "neither zone has both flags -> zone_count 0 (matches "
                             "safety_guard_input_t's own 'no active zones' contract)");
    TEST_CHECK(max_setpoint == 0.0f, "no eligible zone -> max_setpoint_c 0.0f");
    TEST_CHECK(nearest == 0.0f, "no eligible zone -> nearest_measured_c 0.0f");
}

static void test_reduce_zones_max_setpoint(void)
{
    TEST_SECTION("context_reduce_zones -- max_setpoint_c is the HIGHEST eligible setpoint");

    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 3;
    uint8_t both = CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID;
    ctx.zones[0] = make_zone(0, both, 850.0f, 840.0f);
    ctx.zones[1] = make_zone(1, both, 950.0f, 945.0f); // highest setpoint
    ctx.zones[2] = make_zone(2, both, 700.0f, 705.0f);

    uint8_t count = 0;
    float max_setpoint = 0.0f;
    float nearest = 0.0f;
    // tc_c = 943.0 -> zone 1 (945.0) is the nearest match too.
    context_reduce_zones(&ctx, 943.0f, &count, &max_setpoint, &nearest, NULL);

    TEST_CHECK(count == 3u, "all three zones eligible -> zone_count 3");
    TEST_CHECK(max_setpoint == 950.0f, "max_setpoint_c is zone 1's 950.0C, the highest of the three");
    TEST_CHECK(nearest == 945.0f, "nearest_measured_c is zone 1's 945.0C (|943-945|=2, smallest diff)");
}

static void test_reduce_zones_nearest_ignores_max_setpoint_zone(void)
{
    TEST_SECTION("context_reduce_zones -- nearest match is independent of which zone has the max setpoint");

    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 2;
    uint8_t both = CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID;
    ctx.zones[0] = make_zone(0, both, 1200.0f, 400.0f); // highest setpoint, but far from tc_c
    ctx.zones[1] = make_zone(1, both, 300.0f, 401.5f);  // lower setpoint, strictly nearest to tc_c

    uint8_t count = 0;
    float max_setpoint = 0.0f;
    float nearest = 0.0f;
    context_reduce_zones(&ctx, 401.0f, &count, &max_setpoint, &nearest, NULL);

    TEST_CHECK(count == 2u, "both zones eligible");
    TEST_CHECK(max_setpoint == 1200.0f, "max_setpoint_c still tracks zone 0's higher setpoint");
    TEST_CHECK(nearest == 401.5f,
                "nearest_measured_c is zone 1's 401.5C (|401-401.5|=0.5, strictly closer than "
                "zone 0's |401-400|=1) even though zone 0 has the higher setpoint -- the two "
                "scalars are computed independently, S2 and S10 ask genuinely different "
                "questions of the same zone array");
}

static void test_reduce_zones_ineligible_zone_excluded_from_both(void)
{
    TEST_SECTION("context_reduce_zones -- an ineligible zone is excluded from both scalars even "
                  "when it would otherwise win");

    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 2;
    uint8_t both = CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID;
    // Zone 0 would win both the max-setpoint and nearest-match comparisons,
    // but it is not ACTIVE (profile not running on it) -- must be excluded.
    ctx.zones[0] = make_zone(0, CONTEXT_ZONE_FLAG_MEASURED_VALID, 5000.0f, 500.0f);
    ctx.zones[1] = make_zone(1, both, 300.0f, 250.0f);

    uint8_t count = 0;
    float max_setpoint = 0.0f;
    float nearest = 0.0f;
    context_reduce_zones(&ctx, 500.0f, &count, &max_setpoint, &nearest, NULL);

    TEST_CHECK(count == 1u, "only zone 1 is eligible");
    TEST_CHECK(max_setpoint == 300.0f, "zone 0's 5000.0C setpoint must not leak through -- not ACTIVE");
    TEST_CHECK(nearest == 250.0f, "zone 0's exact-match 500.0C reading must not leak through -- not ACTIVE");
}

static void test_reduce_zones_null_outputs_no_crash(void)
{
    TEST_SECTION("context_reduce_zones -- NULL output pointers are tolerated");

    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] =
        make_zone(0, CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID, 900.0f, 895.0f);

    // Must not crash with any subset of NULL outputs.
    context_reduce_zones(&ctx, 900.0f, NULL, NULL, NULL, NULL);
    uint8_t count = 0;
    context_reduce_zones(&ctx, 900.0f, &count, NULL, NULL, NULL);
    TEST_CHECK(count == 1u, "count still written when the two float outputs are NULL");
}

static void test_reduce_zones_safety_tc_s2_only(void)
{
    TEST_SECTION("context_reduce_zones -- WP-0 SOURCE_SAFETY_TC zone bounds S2 only");
    TEST_CHECK(CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC == KILNLINK_ZONE_FLAG_SOURCE_SAFETY_TC,
               "SaftyFW SOURCE_SAFETY_TC mirrors kilnlink_context.h");
    TEST_CHECK(KILNLINK_PROTOCOL_VERSION >= KILNLINK_PROTOCOL_VERSION_ZONE_SAFETY_TC, "protocol >= 19");
    uint8_t count = 9, s2only = 9;
    float max_setpoint = -1.0f, nearest = -1.0f;
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(0, CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC, 1000.0f, NAN);
    context_reduce_zones(&ctx, 900.0f, &count, &max_setpoint, &nearest, &s2only);
    TEST_CHECK(count == 0 && s2only == 1 && max_setpoint == 1000.0f, "J7-only: not working, S2 setpoint kept");
    // Even a (wrongly) MEASURED_VALID J7 entry is never a working zone / S10 nearest.
    ctx.zones[0].flags |= CONTEXT_ZONE_FLAG_MEASURED_VALID;
    ctx.zones[0].measured_c = 900.0f;
    context_reduce_zones(&ctx, 900.0f, &count, &max_setpoint, &nearest, &s2only);
    TEST_CHECK(count == 0 && s2only == 1, "J7 flag wins over MEASURED_VALID");
    // Mixed: the J7 zone's higher setpoint raises S2; the working zone owns S10.
    ctx.zone_count = 2;
    ctx.zones[0].flags = CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC;
    ctx.zones[0].measured_c = NAN;
    ctx.zones[1] = make_zone(1, CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID, 800.0f, 790.0f);
    context_reduce_zones(&ctx, 800.0f, &count, &max_setpoint, &nearest, &s2only);
    TEST_CHECK(count == 1 && s2only == 1 && max_setpoint == 1000.0f && nearest == 790.0f, "mixed zones");
    // Inactive J7 zone contributes nothing.
    ctx.zones[0].flags = CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC;
    context_reduce_zones(&ctx, 800.0f, &count, &max_setpoint, &nearest, &s2only);
    TEST_CHECK(s2only == 0 && max_setpoint == 800.0f, "inactive J7 zone ignored");
}

static void test_zone_relay_on_v19_vs_legacy(void)
{
    TEST_SECTION("context_zone_relay_on -- WP-B4 per-zone RELAY_ON only from a v19 peer");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 2;
    ctx.relay_now_mask = 0x01u; /* relay 0 on */
    ctx.zones[0] = make_zone(0, CONTEXT_ZONE_FLAG_ACTIVE, 500.0f, 400.0f);
    ctx.zones[1] = make_zone(1, CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_RELAY_ON, 500.0f, 400.0f);
    ctx.per_zone_relay_flag = false;
    TEST_CHECK(context_zone_relay_on(&ctx, 0) && !context_zone_relay_on(&ctx, 1) && !context_zone_relay_on(&ctx, 2),
               "legacy peer: relay_now_mask bit z");
    ctx.per_zone_relay_flag = true;
    TEST_CHECK(!context_zone_relay_on(&ctx, 0) && context_zone_relay_on(&ctx, 1) && !context_zone_relay_on(&ctx, 2),
               "v19 peer: per-zone flag wins over the mask; absent zone with mask bit off is off");
    ctx.valid = false;
    TEST_CHECK(!context_zone_relay_on(&ctx, 1) && !context_zone_relay_on(NULL, 0), "no valid context -> false");
}

static void test_commanded_now_builder(void)
{
    TEST_SECTION("context_build_commanded_now -- CT map relay 3, v19 per-zone, legacy, LOW-2 fallback");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.relay_now_mask = 0x08u; /* relay 3 on */
    const uint8_t map[3] = {3u, 0u, 0xFFu};
    bool ct[3], zn[3];
    context_build_commanded_now(&ctx, true, map, true, ct, zn);
    TEST_CHECK(ct[0] && !ct[1] && !ct[2], "map value 3 -> relay_now_mask bit 3; 0xFF stays false");
    TEST_CHECK(!zn[0] && !zn[1] && !zn[2], "legacy: zone bits from mask (zones 0..2 off)");
    context_build_commanded_now(&ctx, true, map, false, ct, zn);
    TEST_CHECK(!ct[0], "map not commissioned -> no CT flags");
    ctx.relay_now_mask = 0x02u;
    context_build_commanded_now(&ctx, true, map, true, ct, zn);
    TEST_CHECK(!zn[0] && zn[1] && !zn[2], "legacy path: relay_now_mask bit z");
    ctx.per_zone_relay_flag = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(0, CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_RELAY_ON, 500.0f, 400.0f);
    context_build_commanded_now(&ctx, true, map, true, ct, zn);
    TEST_CHECK(zn[0] && zn[1] && !zn[2], "v19: entry flag for zone 0; LOW-2 fallback to mask for zone 1 (no entry)");
    ctx.relay_now_mask = 0x00u;
    context_build_commanded_now(&ctx, true, map, true, ct, zn);
    TEST_CHECK(zn[0] && !zn[1], "v19 entry flag wins over the mask; no entry + mask off -> false");
    context_build_commanded_now(&ctx, false, map, true, ct, zn);
    TEST_CHECK(!ct[0] && !zn[0], "no valid context -> all false");
}

static void test_ct_channel_map_accepts_relay_3(void)
{
    TEST_SECTION("B3: ct_channel_map accepts relay ids 0..3, rejects 4");
    config_store_record_t rec;
    config_store_default(&rec);
    kilnlink_param_value_t v;
    memset(&v, 0, sizeof v);
    v.u8_val = 3u;
    TEST_CHECK(config_params_set(&rec, 0x0106u, KILNLINK_PARAM_TYPE_U8, v) && rec.ct_channel_map[0] == 3u,
               "relay id 3 accepted");
    v.u8_val = 4u;
    TEST_CHECK(!config_params_set(&rec, 0x0107u, KILNLINK_PARAM_TYPE_U8, v), "relay id 4 rejected");
    /* LOW-3: a loaded record with an out-of-range map byte is refused; 0xFF (uncommissioned) is not. */
    config_store_default(&rec);
    const char *f = NULL, *r = NULL;
    config_params_reject_reason_t why;
    rec.ct_channel_map[1] = 4u;
    TEST_CHECK(!config_params_validate_ranges(&rec, &f, &r, &why), "LOW-3: ct_channel_map byte 4 refused on load");
    rec.ct_channel_map[1] = 0xFFu;
    TEST_CHECK(config_params_validate_ranges(&rec, &f, &r, &why), "LOW-3: ct_channel_map 0xFF accepted");
    rec.ct_channel_map[1] = 3u;
    TEST_CHECK(config_params_validate_ranges(&rec, &f, &r, &why), "LOW-3: ct_channel_map 3 accepted");
}

static void test_wiring_scans_b3_b4(void)
{
    TEST_SECTION("B3/B4 wiring: safety_core relay ids and per-zone helper, link_task v19 gate");
    static const char *sc[] = {"../src/tasks/safety_core.c", "src/tasks/safety_core.c",
                               "firmware/SaftyFW/src/tasks/safety_core.c"};
    char *t = test_read_source_anchored(__FILE__, sc[0], sc, 3);
    TEST_CHECK(t && strstr(t, "context_build_commanded_now(&ctx, context_valid") != NULL,
               "safety_core builds commanded-now via context_build_commanded_now");
    free(t);
    static const char *lt[] = {"../src/tasks/link_task.c", "src/tasks/link_task.c",
                               "firmware/SaftyFW/src/tasks/link_task.c"};
    t = test_read_source_anchored(__FILE__, lt[0], lt, 3);
    TEST_CHECK(t && strstr(t, "s_peer_announce.version >= KILNLINK_PROTOCOL_VERSION_ZONE_SAFETY_TC") != NULL,
               "link_task gates the per-zone flag on peer protocol >= 19");
    free(t);
}

static void test_reduce_zones_overrun_zone_count_clamped(void)
{
    TEST_SECTION("context_reduce_zones -- a wire zone_count above CONTEXT_SNAPSHOT_MAX_ZONES is "
                  "clamped, never read out of bounds");

    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    // Untrusted/corrupt input: zone_count claims more than the array holds.
    // link_frame_unpack_context() already rejects this on the wire, but
    // context_reduce_zones() must not assume that validation ran -- defense
    // in depth for a struct that could, in principle, reach here some other
    // way.
    ctx.zone_count = (uint8_t)(CONTEXT_SNAPSHOT_MAX_ZONES + 5u);
    for (uint8_t i = 0; i < CONTEXT_SNAPSHOT_MAX_ZONES; i++) {
        ctx.zones[i] =
            make_zone(i, CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID, 100.0f * (i + 1),
                       100.0f * (i + 1));
    }

    uint8_t count = 0;
    float max_setpoint = 0.0f;
    float nearest = 0.0f;
    context_reduce_zones(&ctx, 999.0f, &count, &max_setpoint, &nearest, NULL);

    TEST_CHECK(count == CONTEXT_SNAPSHOT_MAX_ZONES,
                "clamped to CONTEXT_SNAPSHOT_MAX_ZONES, not the corrupt wire count");
}

// --- current_any_present ------------------------------------------------------
// 2026-08-24: current_any_present() used to recompute `amps[n] > i_present_a`
// itself (taking i_present_a as a parameter). It now just ORs the already-
// decided `present[n]` fact -- current_sense.c computes that, decoupled
// from k_ct_v_per_a, via current_presence_policy.h (see test_current_
// presence_policy.c for that decision's own coverage). These tests now
// exercise the OR itself, not a threshold comparison.

static void test_current_any_present_all_false(void)
{
    TEST_SECTION("current_any_present -- all three channels' present[n] false -> false");

    current_snapshot_t cur;
    memset(&cur, 0, sizeof(cur));
    cur.present[0] = false;
    cur.present[1] = false;
    cur.present[2] = false;

    TEST_CHECK(!current_any_present(&cur), "all three present[n] false -> not present");
}

static void test_current_any_present_one_channel_true(void)
{
    TEST_SECTION("current_any_present -- one channel's present[n] true -> true");

    current_snapshot_t cur;
    memset(&cur, 0, sizeof(cur));
    cur.present[0] = false;
    cur.present[1] = true;
    cur.present[2] = false;

    TEST_CHECK(current_any_present(&cur), "channel 1 present[1]==true -> present");
}

static void test_current_any_present_ignores_amps(void)
{
    TEST_SECTION("current_any_present -- reads present[n], NOT amps[n] -- this is the whole point "
                  "of the decoupling fix (2026-08-24): a channel can have a nonzero amps[] and "
                  "still read not-present if present[n] says so (and vice versa), because amps[]  "
                  "and present[n] are computed on independent paths in current_sense.c once "
                  "k_ct_v_per_a is uncommissioned");

    current_snapshot_t cur;
    memset(&cur, 0, sizeof(cur));
    cur.amps[0] = 99.0f;   // a large, clearly-"present" amps reading ...
    cur.present[0] = false; // ... but present[n] says otherwise.
    cur.amps[1] = 0.0f;
    cur.amps[2] = 0.0f;

    TEST_CHECK(!current_any_present(&cur),
               "amps[0]==99.0 must NOT make this true -- only present[n] is consulted");
}

static void test_current_any_present_null(void)
{
    TEST_SECTION("current_any_present -- NULL snapshot -> false (conservative default)");

    TEST_CHECK(!current_any_present(NULL), "NULL -> not present, never a crash");
}

// --- link_firing_ceiling_should_apply ---------------------------------------
// SAFETY_MODEL.md section 4, S1 / this task's own link-loss design question:
// a firing ceiling must never be honoured once the context it arrived
// alongside is stale or the link itself is down, but the RAW fact that the
// ESP last claimed an active ceiling must not be conflated with whether that
// claim is still current -- this is the pure combinator safety_core.c's
// safety_core_build_input() calls every tick to decide.
static void test_firing_ceiling_should_apply_both_true(void)
{
    TEST_SECTION("link_firing_ceiling_should_apply -- have_ceiling && context_valid -> true");
    TEST_CHECK(link_firing_ceiling_should_apply(true, true),
               "a recently-received active ceiling with fresh context is applied");
}

static void test_firing_ceiling_should_apply_link_loss(void)
{
    TEST_SECTION("link_firing_ceiling_should_apply -- link loss (context_valid==false) -> false, "
                  "even with a previously-received ceiling");
    TEST_CHECK(!link_firing_ceiling_should_apply(true, false),
               "have_ceiling==true but context_valid==false (link down / stale / degraded) -> "
               "must NOT apply -- this is the actual link-loss hazard this function exists to "
               "prevent: a stale ceiling from a firing that may no longer be running must not "
               "keep tightening (or, if a future change ever loosened the fallback, failing to "
               "protect) S1 once the ESP has gone quiet");
}

static void test_firing_ceiling_should_apply_no_ceiling_ever(void)
{
    TEST_SECTION("link_firing_ceiling_should_apply -- no ceiling ever received -> false regardless "
                  "of context");
    TEST_CHECK(!link_firing_ceiling_should_apply(false, true),
               "context fresh but no SET_FIRING_CEILING ever decoded as active -> false");
    TEST_CHECK(!link_firing_ceiling_should_apply(false, false),
               "neither fact true -> false");
}

// --- context_borrowed_sample_counter_advancing ------------------------------
// SAFETY_MODEL.md section 4, S13 / docs/GUARD_TEST_MATRIX.md section 6 row
// S13's "one-step plumbing gap": borrowed_zone_index was already a real
// config_store field, but nothing compared it against a context frame's
// per-zone sample_counter. This is the pure half of that fix -- see the
// function's own doc comment (snapshots.h) for the zone_index-vs-array-
// position subtlety and the "missing zone doesn't reset remembered state"
// rule this suite exercises directly.

static void test_borrowed_counter_uncommissioned_index(void)
{
    TEST_SECTION("context_borrowed_sample_counter_advancing -- have_index==false -> false, "
                  "state untouched");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(0, 0, 0.0f, 0.0f);
    ctx.zones[0].sample_counter = 5;
    bool known = false;
    uint8_t last = 0;
    bool advancing = context_borrowed_sample_counter_advancing(&ctx, true, false, 0, &known, &last);
    TEST_CHECK(!advancing, "an uncommissioned borrowed_zone_index never reports advancing");
    TEST_CHECK(!known, "an uncommissioned index must not start remembering a counter");
}

static void test_borrowed_counter_context_invalid(void)
{
    TEST_SECTION("context_borrowed_sample_counter_advancing -- context_valid==false -> false, "
                  "state untouched");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(1, 0, 0.0f, 0.0f);
    ctx.zones[0].sample_counter = 7;
    bool known = true;
    uint8_t last = 3;
    bool advancing = context_borrowed_sample_counter_advancing(&ctx, false, true, 1, &known, &last);
    TEST_CHECK(!advancing, "stale/absent context (safety_core.c's own context_valid) never reports "
                           "advancing, matching every other context-gated fact");
    TEST_CHECK(known && last == 3, "a merely-stale tick must not overwrite the remembered counter -- "
                                    "the link can recover a moment later and must compare against the "
                                    "value from before the outage, not a reset one");
}

static void test_borrowed_counter_zone_absent(void)
{
    TEST_SECTION("context_borrowed_sample_counter_advancing -- borrowed zone not in this tick's "
                  "zones[] -> false, remembered state untouched (not a free pass, just not evidence "
                  "either way)");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(2, 0, 0.0f, 0.0f); /* zone 2 present, borrowed zone is 0 */
    bool known = true;
    uint8_t last = 9;
    bool advancing = context_borrowed_sample_counter_advancing(&ctx, true, true, 0, &known, &last);
    TEST_CHECK(!advancing, "the borrowed zone_index simply isn't on the wire this tick -> false");
    TEST_CHECK(known && last == 9, "an absent zone must not reset the remembered counter either");
}

static void test_borrowed_counter_first_sighting_never_advances(void)
{
    TEST_SECTION("context_borrowed_sample_counter_advancing -- first-ever sighting of a zone_index "
                  "-> false (nothing to compare against yet), but records the counter");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(1, 0, 0.0f, 0.0f);
    ctx.zones[0].sample_counter = 42;
    bool known = false;
    uint8_t last = 0;
    bool advancing = context_borrowed_sample_counter_advancing(&ctx, true, true, 1, &known, &last);
    TEST_CHECK(!advancing, "a never-before-seen counter cannot be proven to be advancing yet");
    TEST_CHECK(known && last == 42, "the first reading is still recorded so the NEXT tick has "
                                     "something real to compare against");
}

static void test_borrowed_counter_same_value_not_advancing(void)
{
    TEST_SECTION("context_borrowed_sample_counter_advancing -- unchanged sample_counter -> false "
                  "(this is the actual S13 stall this guard exists to catch)");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(1, 0, 0.0f, 0.0f);
    ctx.zones[0].sample_counter = 42;
    bool known = true;
    uint8_t last = 42;
    bool advancing = context_borrowed_sample_counter_advancing(&ctx, true, true, 1, &known, &last);
    TEST_CHECK(!advancing, "an unchanged counter across ticks is exactly S13's trip condition, not "
                           "a pass");
    TEST_CHECK(last == 42, "the remembered value stays what it was -- still stalled");
}

static void test_borrowed_counter_changed_value_advancing(void)
{
    TEST_SECTION("context_borrowed_sample_counter_advancing -- sample_counter moved -> true, "
                  "records the new value");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(1, 0, 0.0f, 0.0f);
    ctx.zones[0].sample_counter = 43;
    bool known = true;
    uint8_t last = 42;
    bool advancing = context_borrowed_sample_counter_advancing(&ctx, true, true, 1, &known, &last);
    TEST_CHECK(advancing, "a genuinely different counter value is a live, converting thermocouple");
    TEST_CHECK(last == 43, "the new value replaces the old one for the next comparison");
}

static void test_borrowed_counter_wraparound_advancing(void)
{
    TEST_SECTION("context_borrowed_sample_counter_advancing -- 255 -> 0 wraparound still counts as "
                  "advancing (plain != comparison, no ordering assumed)");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(1, 0, 0.0f, 0.0f);
    ctx.zones[0].sample_counter = 0;
    bool known = true;
    uint8_t last = 255;
    bool advancing = context_borrowed_sample_counter_advancing(&ctx, true, true, 1, &known, &last);
    TEST_CHECK(advancing, "wrapping from 255 back to 0 is still a genuinely different value, not a "
                          "stall");
}

static void test_borrowed_counter_zone_index_not_array_position(void)
{
    TEST_SECTION("context_borrowed_sample_counter_advancing -- borrowed zone found by zone_index, "
                  "NOT by its position in zones[]");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 3;
    /* Wire order deliberately scrambled relative to zone_index -- zone 2's
     * data sits at array position 0, exactly the case link_frame_unpack_
     * context() can produce and this function's own doc comment warns about. */
    ctx.zones[0] = make_zone(2, 0, 0.0f, 0.0f);
    ctx.zones[0].sample_counter = 99;
    ctx.zones[1] = make_zone(0, 0, 0.0f, 0.0f);
    ctx.zones[1].sample_counter = 11;
    ctx.zones[2] = make_zone(1, 0, 0.0f, 0.0f);
    ctx.zones[2].sample_counter = 22;
    bool known = true;
    uint8_t last = 98; /* previous reading for zone_index 2 */
    bool advancing = context_borrowed_sample_counter_advancing(&ctx, true, true, 2, &known, &last);
    TEST_CHECK(advancing, "zone_index 2's counter (99, at array slot 0) moved from 98 -- must be "
                          "found despite not being at array position 2");
    TEST_CHECK(last == 99, "the CORRECT zone's counter (99) was recorded, not array-position 2's "
                           "(22, zone_index 1) or any other slot's");
}

// --- context_borrowed_type_mismatch ------------------------------------------
// docs/THERMOCOUPLE.md "Type checking a borrowed channel" / its own open
// checklist item "Borrowed tc_type compared against borrowed_type_expected".
// Not a SAFETY_MODEL.md guard -- a diagnostic comparison, same shape as
// context_borrowed_sample_counter_advancing() above (found by zone_index,
// gated by have_index/context_valid, an absent zone is not evidence either
// way).

static void test_borrowed_type_uncommissioned_index(void)
{
    TEST_SECTION("context_borrowed_type_mismatch -- have_index==false -> false even though the "
                  "wire type differs");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(0, 0, 0.0f, 0.0f);
    ctx.zones[0].tc_type = 5;
    bool mismatch = context_borrowed_type_mismatch(&ctx, true, false, 0, 2);
    TEST_CHECK(!mismatch, "an uncommissioned borrowed_zone_index never reports a mismatch");
}

static void test_borrowed_type_context_invalid(void)
{
    TEST_SECTION("context_borrowed_type_mismatch -- context_valid==false -> false");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(1, 0, 0.0f, 0.0f);
    ctx.zones[0].tc_type = 5;
    bool mismatch = context_borrowed_type_mismatch(&ctx, false, true, 1, 2);
    TEST_CHECK(!mismatch, "a stale/absent context never reports a mismatch, matching every other "
                          "context-gated fact");
}

static void test_borrowed_type_zone_absent(void)
{
    TEST_SECTION("context_borrowed_type_mismatch -- borrowed zone not in this tick's zones[] -> "
                  "false, not evidence either way");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(2, 0, 0.0f, 0.0f); /* zone 2 present, borrowed zone is 0 */
    ctx.zones[0].tc_type = 9;
    bool mismatch = context_borrowed_type_mismatch(&ctx, true, true, 0, 2);
    TEST_CHECK(!mismatch, "the borrowed zone_index simply isn't on the wire this tick -> false");
}

static void test_borrowed_type_matches(void)
{
    TEST_SECTION("context_borrowed_type_mismatch -- reported tc_type equals borrowed_type_expected "
                  "-> false");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(1, 0, 0.0f, 0.0f);
    ctx.zones[0].tc_type = 3;
    bool mismatch = context_borrowed_type_mismatch(&ctx, true, true, 1, 3);
    TEST_CHECK(!mismatch, "same type on both sides is not a mismatch");
}

static void test_borrowed_type_differs(void)
{
    TEST_SECTION("context_borrowed_type_mismatch -- reported tc_type differs from "
                  "borrowed_type_expected -> true (this is the case this function exists to catch: "
                  "the main board's channel was reconfigured underneath us)");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(1, 0, 0.0f, 0.0f);
    ctx.zones[0].tc_type = 5; /* e.g. MAX31856_TC_TYPE_R */
    bool mismatch = context_borrowed_type_mismatch(&ctx, true, true, 1, 3); /* expected Type J */
    TEST_CHECK(mismatch, "a genuinely different reported tc_type must be flagged");
}

static void test_borrowed_type_zone_index_not_array_position(void)
{
    TEST_SECTION("context_borrowed_type_mismatch -- borrowed zone found by zone_index, NOT by its "
                  "position in zones[]");
    context_snapshot_t ctx = empty_context();
    ctx.valid = true;
    ctx.zone_count = 3;
    /* Wire order deliberately scrambled relative to zone_index, same trap as
     * the sample_counter suite above. */
    ctx.zones[0] = make_zone(2, 0, 0.0f, 0.0f);
    ctx.zones[0].tc_type = 5; /* zone_index 2 -- the one under test, mismatched */
    ctx.zones[1] = make_zone(0, 0, 0.0f, 0.0f);
    ctx.zones[1].tc_type = 3; /* zone_index 0 -- matches, must NOT be what gets compared */
    ctx.zones[2] = make_zone(1, 0, 0.0f, 0.0f);
    ctx.zones[2].tc_type = 3; /* zone_index 1 -- matches, must NOT be what gets compared */
    bool mismatch = context_borrowed_type_mismatch(&ctx, true, true, 2, 3);
    TEST_CHECK(mismatch, "zone_index 2's tc_type (5, at array slot 0) must be the one compared, "
                         "despite not being at array position 2 -- comparing by array position "
                         "would find zone_index 1's matching 3 instead and wrongly report no "
                         "mismatch");
}

/* AT: zone TC reduction (context_reduce_hottest / context_zone_working). */
static bool at_plausible_k(uint8_t tc_type, float c)
{
    (void)tc_type;
    return c >= -200.0f && c <= 1372.0f;
}

static void at_make_ctx(context_snapshot_t *ctx, float c0, float c1)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->valid = true;
    ctx->zone_count = 2;
    for (int i = 0; i < 2; i++) {
        ctx->zones[i].zone_index = (uint8_t)i;
        ctx->zones[i].flags = CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID;
        ctx->zones[i].measured_c = (i == 0) ? c0 : c1;
    }
}

static bool at_above_k(uint8_t tc_type, float c)
{
    (void)tc_type;
    return c > 1372.0f;
}

static void test_at_over_range_zone(void)
{
    context_snapshot_t ctx;
    context_zone_track_t tr[CONTEXT_SNAPSHOT_MAX_ZONES];
    context_zone_reduction_t r;
    memset(tr, 0, sizeof(tr));
    at_make_ctx(&ctx, 1380.0f, 900.0f);
    context_reduce_hottest_ex(&ctx, true, false, 1000u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    ctx.zones[0].sample_counter++;
    ctx.zones[1].sample_counter++;
    context_reduce_hottest_ex(&ctx, true, false, 1100u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    TEST_CHECK(r.over_any && r.over_c == 1380.0f, "MED-2: over-range zone value reported, not dropped");
    TEST_CHECK(r.working_count == 1u && r.hot_max_c == 900.0f, "MED-2: over-range zone is not a working zone");
    at_make_ctx(&ctx, -300.0f, 900.0f);
    context_reduce_hottest_ex(&ctx, true, false, 1200u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    TEST_CHECK(!r.over_any, "MED-2: an implausibly LOW zone value stays excluded");
}

static void test_at_duplicate_zone_index(void)
{
    context_snapshot_t ctx;
    context_zone_track_t tr[CONTEXT_SNAPSHOT_MAX_ZONES];
    context_zone_reduction_t r;
    /* AT-14: a duplicate zone_index is never "working" (shared tracker): alternating frozen
     * counters must not look fresh. */
    memset(tr, 0, sizeof(tr));
    at_make_ctx(&ctx, 500.0f, 700.0f);
    ctx.zones[1].zone_index = 0; /* duplicate */
    for (uint32_t k = 0; k < 20u; k++) {
        ctx.zones[0].sample_counter = (uint8_t)(k & 1u); /* alternating, frozen in effect */
        ctx.zones[1].sample_counter = (uint8_t)((k & 1u) ^ 1u);
        context_reduce_hottest_ex(&ctx, true, false, 1000u + k * 1000u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    }
    TEST_CHECK(r.working_count == 0u && !r.working[0], "AT-14: duplicate zone_index is not working");
    /* Still feeds the over-range path with the hotter of the values. */
    at_make_ctx(&ctx, 1380.0f, 1400.0f);
    ctx.zones[1].zone_index = 0;
    context_reduce_hottest_ex(&ctx, true, false, 50000u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    TEST_CHECK(r.over_any && r.over_c == 1400.0f && r.working_count == 0u,
               "AT-14: duplicate over-range values still feed S1 (max)");
    /* AT-17: TCRANGE-flagged zone above max feeds S1; OPEN-flagged does not. */
    at_make_ctx(&ctx, 1380.0f, 900.0f);
    ctx.zones[0].tc_fault = CONTEXT_ZONE_FAULT_TCRANGE;
    context_reduce_hottest_ex(&ctx, true, false, 51000u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    TEST_CHECK(r.over_any && r.over_c == 1380.0f, "AT-17: TCRANGE-flagged zone above max feeds S1");
    ctx.zones[0].tc_fault = CONTEXT_ZONE_FAULT_OPEN;
    context_reduce_hottest_ex(&ctx, true, false, 52000u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    TEST_CHECK(!r.over_any, "AT-17: OPEN-flagged zone above max stays excluded");
}

static void test_at_zone_reduction(void)
{
    context_snapshot_t ctx;
    context_zone_track_t tr[CONTEXT_SNAPSHOT_MAX_ZONES];
    context_zone_reduction_t r;
    memset(tr, 0, sizeof(tr));

    at_make_ctx(&ctx, 500.0f, 900.0f);
    context_reduce_hottest(&ctx, true, false, 1000u, 10.0f, tr, at_plausible_k, &r);
    TEST_CHECK(r.working_count == 0u, "AT: first sight is not working (no advance seen yet)");
    ctx.zones[0].sample_counter = 1;
    ctx.zones[1].sample_counter = 1;
    context_reduce_hottest(&ctx, true, false, 1100u, 10.0f, tr, at_plausible_k, &r);
    TEST_CHECK(r.working_count == 2u && r.hot_max_c == 900.0f, "AT: advancing zones work, hottest reported");

    /* zone 1 stops advancing: after stale_s it is excluded and flagged stalled */
    ctx.zones[0].sample_counter = 2;
    context_reduce_hottest(&ctx, true, false, 11200u, 10.0f, tr, at_plausible_k, &r);
    TEST_CHECK(r.working[0] && !r.working[1] && r.stalled_any, "AT: stalled zone excluded and flagged");
    TEST_CHECK(r.hot_max_c == 500.0f, "AT: excluded zone does not drive the hottest value");

    /* faults, NaN, implausible, s6b, invalid context */
    ctx.zones[0].sample_counter = 3;
    ctx.zones[1].sample_counter = 3;
    ctx.zones[1].tc_fault = CONTEXT_ZONE_FAULT_OPEN;
    context_reduce_hottest(&ctx, true, false, 11300u, 10.0f, tr, at_plausible_k, &r);
    TEST_CHECK(!r.working[1], "AT: OPEN fault zone not working");
    ctx.zones[1].tc_fault = CONTEXT_ZONE_FAULT_TCRANGE;
    ctx.zones[1].sample_counter = 4;
    context_reduce_hottest(&ctx, true, false, 11400u, 10.0f, tr, at_plausible_k, &r);
    TEST_CHECK(!r.working[1] && r.tcrange[1], "AT: TCRANGE fault zone not working, flagged tcrange");
    ctx.zones[1].tc_fault = CONTEXT_ZONE_FAULT_TCRANGE | CONTEXT_ZONE_FAULT_OPEN;
    ctx.zones[1].sample_counter = 41;
    context_reduce_hottest(&ctx, true, false, 11450u, 10.0f, tr, at_plausible_k, &r);
    TEST_CHECK(!r.working[1] && !r.tcrange[1], "SR-33 open: OPEN|TCRANGE zone not working, NOT flagged tcrange");
    ctx.zones[1].tc_fault = 0;
    ctx.zones[1].measured_c = NAN;
    ctx.zones[1].sample_counter = 5;
    context_reduce_hottest(&ctx, true, false, 11500u, 10.0f, tr, at_plausible_k, &r);
    TEST_CHECK(!r.working[1], "AT: NaN zone not working");
    ctx.zones[1].measured_c = 5000.0f;
    ctx.zones[1].sample_counter = 6;
    context_reduce_hottest(&ctx, true, false, 11600u, 10.0f, tr, at_plausible_k, &r);
    TEST_CHECK(!r.working[1], "AT: implausible zone not working");
    ctx.zones[0].sample_counter = 7;
    context_reduce_hottest(&ctx, true, true, 11700u, 10.0f, tr, at_plausible_k, &r);
    TEST_CHECK(r.working_count == 0u, "AT: S6b active leaves no working zone");
    context_reduce_hottest(&ctx, false, false, 11800u, 10.0f, tr, at_plausible_k, &r);
    TEST_CHECK(r.working_count == 0u, "AT: invalid context leaves no working zone");
}

/* LOW-7: every zone and context flag mirrors the CommonFW definition. */
_Static_assert(CONTEXT_FLAG_PROFILE_RUNNING == KILNLINK_CONTEXT_FLAG_PROFILE_RUNNING, "mirror PROFILE_RUNNING");
_Static_assert(CONTEXT_FLAG_ANY_ZONE_FAULTED == KILNLINK_CONTEXT_FLAG_ANY_ZONE_FAULTED, "mirror ANY_ZONE_FAULTED");
_Static_assert(CONTEXT_FLAG_HEAT_REQUESTED == KILNLINK_CONTEXT_FLAG_HEAT_REQUESTED, "mirror HEAT_REQUESTED");
_Static_assert(CONTEXT_FLAG_CONTEXT_VALID == KILNLINK_CONTEXT_FLAG_CONTEXT_VALID, "mirror CONTEXT_VALID");
_Static_assert(CONTEXT_FLAG_SIM_PLANT == KILNLINK_CONTEXT_FLAG_SIM_PLANT, "mirror SIM_PLANT");
_Static_assert(CONTEXT_FLAG_HEAT_OWNER_ACTIVE == KILNLINK_CONTEXT_FLAG_HEAT_OWNER_ACTIVE, "mirror HEAT_OWNER_ACTIVE");
_Static_assert(CONTEXT_ZONE_FLAG_MEASURED_VALID == KILNLINK_ZONE_FLAG_MEASURED_VALID, "mirror MEASURED_VALID");
_Static_assert(CONTEXT_ZONE_FLAG_ACTIVE == KILNLINK_ZONE_FLAG_ACTIVE, "mirror ACTIVE");
_Static_assert(CONTEXT_ZONE_FLAG_RELAY_ON == KILNLINK_ZONE_FLAG_RELAY_ON, "mirror RELAY_ON");
_Static_assert(CONTEXT_ZONE_FLAG_GUARD_TRIPPED == KILNLINK_ZONE_FLAG_GUARD_TRIPPED, "mirror GUARD_TRIPPED");
_Static_assert(CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC == KILNLINK_ZONE_FLAG_SOURCE_SAFETY_TC, "mirror SOURCE_SAFETY_TC");

/* MED-1: an entry flagged SOURCE_SAFETY_TC (the Pico's own J7 echoed back) with MEASURED_VALID and
 * a hot value is never working / over / stalled / tcrange in context_reduce_hottest_ex. */
static void test_j7_flag_excluded_from_every_consumer(void)
{
    TEST_SECTION("MED-1 -- SOURCE_SAFETY_TC entry with MEASURED_VALID is not a working/over/stalled/tcrange zone");
    const uint8_t fl = CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID | CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC;
    context_zone_t z = make_zone(0, fl, 1000.0f, 1400.0f);
    TEST_CHECK(!context_zone_working(&z, true, false, true, NULL), "context_zone_working false for J7-flagged entry");
    z.flags = (uint8_t)(fl & ~CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC);
    TEST_CHECK(context_zone_working(&z, true, false, true, NULL), "sanity: same entry without the flag is working");

    context_snapshot_t ctx = empty_context();
    context_zone_track_t tr[CONTEXT_SNAPSHOT_MAX_ZONES];
    context_zone_reduction_t r;
    memset(tr, 0, sizeof(tr));
    ctx.valid = true;
    ctx.zone_count = 1;
    ctx.zones[0] = make_zone(0, fl, 1000.0f, 1400.0f);
    context_reduce_hottest_ex(&ctx, true, false, 1000u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    ctx.zones[0].sample_counter++;
    context_reduce_hottest_ex(&ctx, true, false, 1100u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    TEST_CHECK(r.working_count == 0u && !r.working[0] && r.hot_max_c == 0.0f, "working count / hottest: J7 entry excluded");
    TEST_CHECK(!r.over_any, "S1 over: J7 entry above max does not feed S1");
    ctx.zones[0].measured_c = 900.0f;
    ctx.zones[0].sample_counter++;
    context_reduce_hottest_ex(&ctx, true, false, 1200u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    context_reduce_hottest_ex(&ctx, true, false, 60000u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    TEST_CHECK(!r.stalled_any, "S13 stalled: J7 entry never flags stalled");
    ctx.zones[0].tc_fault = CONTEXT_ZONE_FAULT_TCRANGE;
    context_reduce_hottest_ex(&ctx, true, false, 60100u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    TEST_CHECK(!r.tcrange[0], "SR-33 tcrange: J7 entry never a tcrange candidate");
    /* S2 setpoint still counted (reduce_zones owns that). */
    uint8_t count = 9, s2only = 9;
    float mx = 0.0f, nr = 0.0f;
    ctx.zones[0].tc_fault = 0;
    context_reduce_zones(&ctx, 900.0f, &count, &mx, &nr, &s2only);
    TEST_CHECK(count == 0u && s2only == 1u && mx == 1000.0f, "J7 entry still bounds S2 setpoint only");
}

/* LOW-1: per_zone_relay_flag is computed after the session apply and requires a known announce. */
static void test_per_zone_flag_after_session_apply(void)
{
    TEST_SECTION("LOW-1 -- link_task.c computes per_zone_relay_flag after link_staging_apply_context_session");
    static const char *const cand[] = {"../src/tasks/link_task.c", "src/tasks/link_task.c",
                                       "firmware/SaftyFW/src/tasks/link_task.c"};
    char *t = test_read_source_anchored(__FILE__, cand[0], cand, 3);
    TEST_CHECK(t != NULL, "link_task.c readable");
    if (t == NULL) {
        return;
    }
    const char *apply = strstr(t, "link_staging_apply_context_session(&s_staging");
    const char *flag = strstr(t, "snap.per_zone_relay_flag =");
    TEST_CHECK(apply != NULL && flag != NULL && apply < flag, "session apply precedes the flag computation");
    const char *semi = flag ? strchr(flag, ';') : NULL;
    const char *known = flag ? strstr(flag, "s_peer_announce.known") : NULL;
    TEST_CHECK(known != NULL && semi != NULL && known < semi, "flag requires s_peer_announce.known");
    TEST_CHECK(flag != NULL && strstr(flag + 1, "snap.per_zone_relay_flag =") == NULL, "flag assigned exactly once");
    free(t);
}

/* j7ride: the liveness proof of a forwarded zone (conversion counter advancing, value not stuck while heat requested). */
static void j7_ctx(context_snapshot_t *ctx, bool v20, uint8_t flags, float c0, float c1, uint8_t conv)
{
    at_make_ctx(ctx, c0, c1);
    ctx->conv_counter_valid = v20;
    ctx->flags = flags;
    static uint8_t j7_sc;
    j7_sc++;
    ctx->zones[0].sample_counter = j7_sc;
    ctx->zones[1].sample_counter = j7_sc;
    ctx->zones[0].conv_counter = conv;
    ctx->zones[1].conv_counter = conv;
}

static void test_j7ride_zone_proof(void)
{
    TEST_SECTION("j7ride -- a forwarded zone is proven live only while its conversion counter advances and its value is not stuck");
    context_snapshot_t ctx;
    context_zone_track_t tr[CONTEXT_SNAPSHOT_MAX_ZONES];
    context_zone_reduction_t r;
    uint32_t t = 1000u;
    /* healthy: counter and value both change every 500 ms frame */
    memset(tr, 0, sizeof(tr));
    for (int k = 0; k < 6; k++) {
        j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.0f + (float)k * 0.01f, 610.0f + (float)k * 0.01f, (uint8_t)(k * 5));
        t += 500u;
        context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
    }
    TEST_CHECK(r.proven_count == 2 && r.proven[0] && r.proven[1] && r.working_count == 2, "healthy zones are proven");
    TEST_CHECK(r.proven_hot_max_c > 610.0f, "proven hot max is the hottest proven reading");
    /* old peer (conv_counter_valid false): working but never proven */
    memset(tr, 0, sizeof(tr));
    for (int k = 0; k < 6; k++) {
        j7_ctx(&ctx, false, CONTEXT_FLAG_HEAT_REQUESTED, 600.0f + (float)k, 610.0f + (float)k, (uint8_t)(k * 5));
        t += 500u;
        context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
    }
    TEST_CHECK(r.working_count == 2 && r.proven_count == 0, "a pre-20 peer: zones work but are never proven");
    /* value stuck (bit-identical) with heat requested: proven until 60 s of heat, then unproven (counter keeps advancing) */
    memset(tr, 0, sizeof(tr));
    uint8_t conv = 0;
    bool proven_at_50 = false, proven_at_61 = true;
    for (int k = 0; k <= 130; k++) {
        conv = (uint8_t)(conv + 5u);
        j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.0f, 610.0f + (float)k * 0.01f, conv);
        t += 500u;
        context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        if (k == 100) proven_at_50 = r.proven[0];
        if (k == 124) proven_at_61 = r.proven[0];
    }
    TEST_CHECK(proven_at_50, "a stuck value is still proven at 50 s of heat");
    TEST_CHECK(!proven_at_61 && !r.proven[0] && r.proven[1] && r.working[0], "a stuck value is unproven after 60 s of heat; the changing zone stays proven");
    TEST_CHECK(tr[0].longest_identical_s >= 60u && tr[0].longest_identical_s < 70u && tr[1].longest_identical_s == 0u, "longest identical run diagnostic");
    /* the value moves again: proven again at once */
    j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.01f, 620.0f, (uint8_t)(conv + 5u));
    t += 500u;
    context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
    TEST_CHECK(r.proven[0], "a zone whose value changes again is proven again");
    /* stuck value but heat NOT requested: no run accumulates */
    memset(tr, 0, sizeof(tr));
    conv = 0;
    for (int k = 0; k <= 400; k++) {
        conv = (uint8_t)(conv + 5u);
        j7_ctx(&ctx, true, 0u, 600.0f, 610.0f, conv);
        t += 500u;
        context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
    }
    TEST_CHECK(r.proven_count == 2 && tr[0].longest_identical_s == 0u, "no heat requested: an identical value does not unprove a zone");
    /* conversion counter frozen while the value still changes: unproven within 3 s */
    memset(tr, 0, sizeof(tr));
    conv = 0;
    for (int k = 0; k < 6; k++) {
        conv = (uint8_t)(conv + 5u);
        j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.0f + (float)k * 0.01f, 610.0f + (float)k * 0.01f, conv);
        t += 500u;
        context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
    }
    TEST_CHECK(r.proven_count == 2, "counter live: proven before the freeze");
    bool proven_at_2s = false, unproven_by_35 = false;
    for (int k = 0; k < 8; k++) {
        j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 601.0f + (float)k * 0.01f, 611.0f + (float)k * 0.01f, conv);
        t += 500u;
        context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        if (k == 3) proven_at_2s = r.proven_count == 2;
        if (k == 7) unproven_by_35 = r.proven_count == 0;
    }
    TEST_CHECK(proven_at_2s && unproven_by_35 && r.working_count == 2,
               "a frozen conversion counter unproves the zones within 3 s even though sample_counter-style freshness still passes");
    /* u8 wrap: a counter stepping 250..255,0..15 (one per 500 ms frame, 11 s) must stay proven THROUGH and AFTER the wrap
     * (a compare that is not wrap-safe, e.g. ">", stops advancing at 255 and unproves within 3 s); a stall never is. */
    {
        memset(tr, 0, sizeof(tr));
        for (unsigned k = 0; k < 22; k++) {
            j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.0f + (float)k * 0.01f, 610.0f + (float)k * 0.01f, (uint8_t)(250u + k));
            t += 500u;
            context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        }
        TEST_CHECK(r.proven_count == 2, "L2: 250..255,0..15 stays proven across the u8 wrap");
        for (int k = 0; k < 8; k++) {
            j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 601.0f + (float)k * 0.01f, 611.0f + (float)k * 0.01f, 15u);
            t += 500u;
            context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        }
        TEST_CHECK(r.proven_count == 0, "L2: a counter stalled after the wrap is not an advance");
    }
    /* exactly 60 s of identical value with heat is still proven (<= 60), 60.5 s is not */
    {
        memset(tr, 0, sizeof(tr));
        uint8_t cv = 0;
        bool at60 = false, at605 = true;
        for (int k = 0; k <= 121; k++) {
            cv = (uint8_t)(cv + 1u);
            j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.0f, 610.0f + (float)k * 0.01f, cv);
            t += 500u;
            context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
            if (k == 120) at60 = r.proven[0];
            if (k == 121) at605 = r.proven[0];
        }
        TEST_CHECK(at60 && !at605, "the value window boundary: proven at exactly 60.0 s identical, unproven at 60.5 s");
    }
    /* HEAT_OWNER_ACTIVE alone also counts as heat requested */
    {
        memset(tr, 0, sizeof(tr));
        uint8_t cv = 0;
        for (int k = 0; k <= 130; k++) {
            cv = (uint8_t)(cv + 1u);
            j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_OWNER_ACTIVE, 600.0f, 610.0f + (float)k * 0.01f, cv);
            t += 500u;
            context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        }
        TEST_CHECK(!r.proven[0] && r.proven[1], "HEAT_OWNER_ACTIVE (without HEAT_REQUESTED) counts as heat: a stuck value is unproven");
    }
    /* a long gap between evaluations is not identical-value time (dt capped at 1 s per call) */
    {
        memset(tr, 0, sizeof(tr));
        uint8_t cv = 0;
        for (int k = 0; k < 4; k++) {
            cv = (uint8_t)(cv + 1u);
            j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.0f, 610.0f + (float)k * 0.01f, cv);
            t += 500u;
            context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        }
        cv = (uint8_t)(cv + 1u);
        j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.0f, 610.5f, cv);
        t += 200000u; /* 200 s without a valid evaluation */
        context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        TEST_CHECK(r.proven[0] && tr[0].longest_identical_s < 10u, "a 200 s gap between evaluations adds at most 1 s to the identical run");
    }
    /* H1: the working hot max includes an unproven zone; the proven hot max is separate and lower */
    {
        memset(tr, 0, sizeof(tr));
        uint8_t cv = 0;
        for (int k = 0; k < 6; k++) {
            cv = (uint8_t)(cv + 1u);
            j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 900.0f, 700.0f + (float)k * 0.01f, cv);
            ctx.zones[0].conv_counter = 7u; /* zone 0 (hot) has a frozen conversion counter: working, never proven */
            t += 500u;
            context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        }
        TEST_CHECK(r.working_count == 2 && r.proven_count == 1 && r.hot_max_c >= 900.0f && r.proven_hot_max_c < 800.0f,
                   "H1: hot_max_c covers the unproven working zone; proven_hot_max_c is the proven subset only");
    }
    /* LOW-1: the baseline comes from the first frame of the NEW generation, never from a frame of the old boot */
    {
        memset(tr, 0, sizeof(tr));
        uint8_t last_gen = 0u;
        uint8_t cv = 170u;
        for (int k = 0; k < 4; k++) { /* old boot: counter 170..173, capable */
            j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.0f + (float)k * 0.01f, 610.0f + (float)k * 0.01f, cv++);
            t += 500u;
            (void)context_proof_gen_sync(tr, &last_gen, 0u);
            context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        }
        TEST_CHECK(context_proof_capable(true, true, tr), "LOW-1: capable on the old boot");
        /* announce: link_task bumps the generation; the published snapshot is still the OLD frame (gen 0): a tick must not baseline on it */
        j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.1f, 610.1f, 173u);
        t += 500u;
        TEST_CHECK(!context_proof_gen_sync(tr, &last_gen, 0u), "LOW-1: a tick between the bump and the first new frame does not reset (old frame, old generation)");
        /* new boot's first frame: generation 1, counter 0 */
        j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.2f, 610.2f, 0u);
        t += 500u;
        TEST_CHECK(context_proof_gen_sync(tr, &last_gen, 1u), "LOW-1: the first frame of the new generation resets the trackers");
        context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        TEST_CHECK(!context_proof_capable(true, true, tr) && r.proven_count == 0, "LOW-1: counter 0 after old-boot 173 is a baseline, not an advance: not capable");
        j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.3f, 610.3f, 1u);
        t += 500u;
        (void)context_proof_gen_sync(tr, &last_gen, 1u);
        context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        TEST_CHECK(context_proof_capable(true, true, tr) && r.proven_count == 2, "LOW-1: the second frame with an advance makes it capable");
    }
    /* MED-2: capability latch */
    {
        memset(tr, 0, sizeof(tr));
        for (int k = 0; k < 8; k++) {
            j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.0f + (float)k * 0.01f, 610.0f + (float)k * 0.01f, 9u);
            t += 500u;
            context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        }
        TEST_CHECK(!context_zone_track_conv_capable(tr) && !context_proof_capable(true, true, tr), "MED-2: a v20 peer whose counter never moves is not capable");
        j7_ctx(&ctx, true, CONTEXT_FLAG_HEAT_REQUESTED, 600.2f, 610.2f, 10u);
        t += 500u;
        context_reduce_hottest_ex(&ctx, true, false, t, 10.0f, tr, at_plausible_k, at_above_k, &r);
        TEST_CHECK(context_proof_capable(true, true, tr) && !context_proof_capable(true, false, tr) && !context_proof_capable(false, true, tr),
                   "MED-2: capable after one advance, only with a valid context and a peer >= 20");
        context_zone_track_proof_reset(tr);
        TEST_CHECK(!context_proof_capable(true, true, tr), "MED-2: the session reset clears the latch");
    }
    /* invalid context: nothing proven, trackers untouched */
    context_reduce_hottest_ex(&ctx, false, false, t + 500u, 10.0f, tr, at_plausible_k, at_above_k, &r);
    TEST_CHECK(r.proven_count == 0 && r.working_count == 0, "invalid context: nothing is proven");
    TEST_CHECK(KILNLINK_PROTOCOL_VERSION >= KILNLINK_PROTOCOL_VERSION_CONV_COUNTER, "protocol >= 20");
}

/* j7ride wiring (source scan: safety_core.c needs FreeRTOS and cannot be built on the host). */
static void test_j7ride_wiring(void)
{
    TEST_SECTION("j7ride -- safety_core.c passes the proven COUNT (tolerance only); link_task gates the counter on peer >= 20");
    static const char *const cand[] = {"../src/tasks/safety_core.c", "src/tasks/safety_core.c",
                                       "firmware/SaftyFW/src/tasks/safety_core.c"};
    char *t = test_read_source_anchored(__FILE__, cand[0], cand, 3);
    TEST_CHECK(t != NULL, "safety_core.c readable");
    if (t != NULL) {
        TEST_CHECK(strstr(t, "zone_red.working_count = zone_red.proven_count;") == NULL && strstr(t, "zone_red.working[zi] = zone_red.proven[zi];") == NULL,
                   "H1: the working set is never replaced by the proven set");
        TEST_CHECK(strstr(t, "zone_red.hot_max_c =") == NULL && strstr(t, "zone_red.hot_max_c=") == NULL,
                   "H1: the hottest working reading is never overwritten by the proven one");
        TEST_CHECK(strstr(t, "context_proof_gen_sync(s_zone_track, &s_proof_last_gen, ctx.proof_gen)") != NULL,
                   "LOW-1: safety_core resets the proof trackers when the snapshot's proof generation changes");
        TEST_CHECK(strstr(t, ".proof_capable = proof_capable,") != NULL &&
                       strstr(t, ".zone_proven_count = proof_capable ? zone_red.proven_count : 0u,") != NULL &&
                       strstr(t, "context_proof_capable(context_valid, ctx.conv_counter_valid, s_zone_track);") != NULL,
                   "proof_capable needs a valid context and a peer >= 20; the proven count reaches the guards only then");
        free(t);
    }
    static const char *const cand2[] = {"../src/tasks/link_task.c", "src/tasks/link_task.c",
                                        "firmware/SaftyFW/src/tasks/link_task.c"};
    char *l = test_read_source_anchored(__FILE__, cand2[0], cand2, 3);
    TEST_CHECK(l != NULL, "link_task.c readable");
    if (l != NULL) {
        const char *f = strstr(l, "snap.conv_counter_valid =");
        const char *semi = f ? strchr(f, ';') : NULL;
        const char *ver = f ? strstr(f, "KILNLINK_PROTOCOL_VERSION_CONV_COUNTER") : NULL;
        TEST_CHECK(f != NULL && ver != NULL && semi != NULL && ver < semi && strstr(f, "s_peer_announce.known") < semi,
                   "conv_counter_valid requires a known announce of protocol >= 20");
        const char *a1 = strstr(l, "link_peer_announce_record(&s_peer_announce");
        const char *a2 = a1 ? strstr(a1, "s_proof_gen++;") : NULL;
        const char *a3 = a1 ? strchr(a1, '}') : NULL;
        TEST_CHECK(a1 != NULL && a2 != NULL && a3 != NULL && a2 < a3, "LOW-1: the announce handler bumps the proof generation");
        const char *p1 = strstr(l, "snap.proof_gen = s_proof_gen;");
        const char *p2 = p1 ? strstr(p1, "link_task_publish_context(&snap);") : NULL;
        const char *bump = strstr(l, "s_proof_gen++;"); /* first bump is the new-session one (comment text is stripped) */
        TEST_CHECK(p1 != NULL && p2 != NULL && p2 - p1 < 300 && bump != NULL && bump < p1,
                   "LOW-1: the generation is stamped into the frame right before it is published, after the new-session bump");
        free(l);
    }
}

void run_test_snapshots(void)
{
    test_j7_flag_excluded_from_every_consumer();
    test_per_zone_flag_after_session_apply();
    test_j7ride_zone_proof();
    test_j7ride_wiring();
    test_at_over_range_zone();
    test_at_zone_reduction();
    test_at_duplicate_zone_index();
    test_reduce_zones_invalid_context();
    test_reduce_zones_non_finite_floats_ineligible();
    test_reduce_zones_unequal_setpoints_take_max_wp6b();
    test_reduce_zones_null_context();
    test_reduce_zones_no_eligible_zones();
    test_reduce_zones_max_setpoint();
    test_reduce_zones_nearest_ignores_max_setpoint_zone();
    test_reduce_zones_ineligible_zone_excluded_from_both();
    test_reduce_zones_null_outputs_no_crash();
    test_reduce_zones_overrun_zone_count_clamped();
    test_reduce_zones_safety_tc_s2_only();
    test_zone_relay_on_v19_vs_legacy();
    test_commanded_now_builder();
    test_ct_channel_map_accepts_relay_3();
    test_wiring_scans_b3_b4();

    test_current_any_present_all_false();
    test_current_any_present_one_channel_true();
    test_current_any_present_ignores_amps();
    test_current_any_present_null();

    test_firing_ceiling_should_apply_both_true();
    test_firing_ceiling_should_apply_link_loss();
    test_firing_ceiling_should_apply_no_ceiling_ever();

    test_borrowed_counter_uncommissioned_index();
    test_borrowed_counter_context_invalid();
    test_borrowed_counter_zone_absent();
    test_borrowed_counter_first_sighting_never_advances();
    test_borrowed_counter_same_value_not_advancing();
    test_borrowed_counter_changed_value_advancing();
    test_borrowed_counter_wraparound_advancing();
    test_borrowed_counter_zone_index_not_array_position();

    test_borrowed_type_uncommissioned_index();
    test_borrowed_type_context_invalid();
    test_borrowed_type_zone_absent();
    test_borrowed_type_matches();
    test_borrowed_type_differs();
    test_borrowed_type_zone_index_not_array_position();
}
